#include <AI/AIChat.hpp>
#include <Stopwatch.hpp>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <spdlog/spdlog.h>
#include <ctime>
#include <chrono>
#include <future>
#include <fstream>
#include <sstream>
#include <array>
#include <cstdio>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#undef SendMessage
#endif

namespace eighty
{
    static nlohmann::json ClaudeImageContent(const std::string& text, const std::vector<uint8_t>& image)
    {
        std::string base64(4 * ((image.size() + 2) / 3) + 1, '\0');
        const int length = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(base64.data()),
                                           image.data(), static_cast<int>(image.size()));
        base64.resize(length);
        return nlohmann::json::array({
            {{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", "image/jpeg"}, {"data", base64}}}},
            {{"type", "text"}, {"text", text}}
        });
    }

    AIChat::AIChat(HttpClient& http, const Config& config)
        : http_(http), config_(config),
          backend_(config.useCLI ? Backend::ClaudeCli : Backend::AnthropicApi)
    {
        for (size_t i = 0; i < profiles_.size(); ++i)
            profiles_[i] = Defaults(static_cast<Backend>(i));

        // Load system prompt from instructions file
        std::ifstream f(config_.promptsDir + "instructions.txt");
        if (f.is_open())
        {
            std::ostringstream ss;
            ss << f.rdbuf();
            systemPrompt_ = ss.str();
            spdlog::info("[AIChat] Loaded system prompt ({} chars)", systemPrompt_.size());
        }
        else
            spdlog::warn("[AIChat] No instructions.txt found in '{}'", config_.promptsDir);

        if (!config_.apiKey.empty())
            spdlog::info("[AIChat] Initialized with model '{}'", config_.model);
    }

    AIChat::CliProfile AIChat::Defaults(Backend backend)
    {
        switch (backend)
        {
        case Backend::ClaudeCli:
            return {"claude", "-p --output-format text",
                    "-p --input-format stream-json --output-format stream-json --verbose --tools \"\""};
        case Backend::CodexCli:
            return {"codex", "exec --json --color never --ephemeral --ignore-user-config "
                    "--skip-git-repo-check --sandbox read-only", "--image {image}"};
        case Backend::GeminiCli:
            return {"gemini", "-p \"\"", {}};
        default:
            return {};
        }
    }

    AIChat::CliProfile AIChat::Profile(Backend backend) const
    {
        std::lock_guard<std::mutex> lock(profilesMutex_);
        return profiles_.at(static_cast<size_t>(backend));
    }

    void AIChat::SetProfile(Backend backend, const CliProfile& profile)
    {
        std::lock_guard<std::mutex> lock(profilesMutex_);
        profiles_.at(static_cast<size_t>(backend)) = profile;
    }

    static constexpr const char* profileKeys[] = {"api", "claude", "codex", "gemini", "custom"};

    std::string AIChat::SaveProfiles() const
    {
        nlohmann::json saved;
        for (size_t i = 1; i < profiles_.size(); ++i)
        {
            const auto profile = Profile(static_cast<Backend>(i));
            saved[profileKeys[i]] = {{"cmd", profile.command}, {"args", profile.args},
                                     {"imageArgs", profile.imageArgs}};
        }
        return saved.dump();
    }

    void AIChat::LoadProfiles(const std::string& json)
    {
        const auto saved = nlohmann::json::parse(json, nullptr, false);
        if (!saved.is_object()) return;
        for (size_t i = 1; i < profiles_.size(); ++i)
        {
            auto it = saved.find(profileKeys[i]);
            if (it == saved.end() || !it->is_object()) continue;
            auto profile = Defaults(static_cast<Backend>(i));
            auto load = [&](const char* key, std::string& value) {
                auto field = it->find(key);
                if (field != it->end() && field->is_string()) value = field->get<std::string>();
            };
            load("cmd", profile.command);
            load("args", profile.args);
            load("imageArgs", profile.imageArgs);
            SetProfile(static_cast<Backend>(i), profile);
        }
    }

    bool AIChat::IsAvailable() const
    {
        const auto backend = GetBackend();
        return backend == Backend::AnthropicApi ? !config_.apiKey.empty() : !Profile(backend).command.empty();
    }

    bool AIChat::SupportsImages() const
    {
        const auto backend = GetBackend();
        if (backend == Backend::AnthropicApi) return true;
        const auto args = Profile(backend).imageArgs;
        return backend == Backend::ClaudeCli ? !args.empty() : args.find("{image}") != std::string::npos;
    }

    ChatResponse AIChat::SendMessage(
        const std::string& message,
        const std::vector<ChatMessage>& history)
    {
        const auto backend = GetBackend();
        if (backend != Backend::AnthropicApi)
            return CallCLI(backend, Profile(backend), systemPrompt_, message, history);
        return CallApi(systemPrompt_, message, history);
    }

    ChatResponse AIChat::SendMessageWithSystem(
        const std::string& systemPrompt,
        const std::string& message,
        const std::vector<ChatMessage>& history)
    {
        const auto backend = GetBackend();
        if (backend != Backend::AnthropicApi)
            return CallCLI(backend, Profile(backend), systemPrompt, message, history);
        return CallApi(systemPrompt, message, history);
    }

    ChatResponse AIChat::CallApi(
        const std::string& systemPrompt,
        const std::string& message,
        const std::vector<ChatMessage>& history,
        const std::vector<uint8_t>& image)
    {
        if (config_.apiKey.empty())
        {
            ChatResponse resp;
            resp.content   = "[dry-run] No API key configured. Set CLAUDE_API_KEY to enable AI chat.";
            resp.timestamp = std::time(nullptr);
            return resp;
        }

        nlohmann::json request;
        request["model"]      = config_.model;
        request["max_tokens"] = config_.maxTokens;

        if (!systemPrompt.empty())
            request["system"] = systemPrompt;

        auto messages = nlohmann::json::array();
        auto trimmed = TrimHistory(history);
        for (auto& msg : trimmed)
            messages.push_back({{"role", msg.role}, {"content", msg.content}});
        // Only append if history doesn't already end with this message
        const bool alreadyAdded = !messages.empty() && messages.back()["role"] == "user" &&
                                  messages.back()["content"] == message;
        if (!alreadyAdded)
            messages.push_back({{"role", "user"}, {"content", message}});
        if (!image.empty())
            messages.back()["content"] = ClaudeImageContent(message, image);
        request["messages"] = messages;

        auto response = http_.Post(
            "https://api.anthropic.com/v1/messages", request.dump(),
            {
                {"x-api-key",         config_.apiKey},
                {"anthropic-version", "2023-06-01"},
                {"content-type",      "application/json"}
            });

        if (!response.Ok())
        {
            ChatResponse resp;
            resp.ok        = false;
            resp.error     = "API call failed: " + std::to_string(response.statusCode) + " " + response.body;
            resp.timestamp = std::time(nullptr);
            spdlog::error("[AIChat] {} | body: {}", resp.error, response.body);
            return resp;
        }

        return ParseResponse(response.body);
    }

    ChatResponse AIChat::CallCLI(
        Backend backend, const CliProfile& profile,
        const std::string& systemPrompt,
        const std::string& message,
        const std::vector<ChatMessage>& history,
        const std::vector<uint8_t>& image)
    {
        ChatResponse resp;
        resp.timestamp = std::time(nullptr);

        const bool useCodex = backend == Backend::CodexCli;
        const bool useClaude = backend == Backend::ClaudeCli;
        const bool useClaudeImage = useClaude && !image.empty();
        const std::string cliName = profile.command;
        const auto& args = useClaudeImage ? profile.imageArgs : profile.args;
        // Command and options are local settings, never interpolated from chat.
        // Allow quoted arguments, but not shell operators or expansion.
        const auto unsafe = [](const std::string& value) {
            return value.find_first_of("&|<>^%!$\x60;\r\n") != std::string::npos ||
                   value.find('\0') != std::string::npos;
        };
        if (cliName.empty() || unsafe(cliName) || cliName.find('"') != std::string::npos ||
            unsafe(args) || unsafe(profile.imageArgs) ||
            args.find_first_of("()") != std::string::npos ||
            profile.imageArgs.find_first_of("()") != std::string::npos)
        {
            resp.ok = false;
            resp.error = "Use an executable name or path and plain arguments without shell operators.";
            return resp;
        }
        if (!image.empty() && (useClaude ? args.empty() : profile.imageArgs.find("{image}") == std::string::npos))
        {
            resp.ok = false;
            resp.error = "Configure image arguments for this CLI before using F10.";
            return resp;
        }
        std::string cmd = "\"" + cliName + "\" " + args;

        // Build the full prompt with conversation history.
        // The CLI is stateless, so we include prior turns as context.
        std::string fullMessage;
        if ((!useClaude || useClaudeImage) && !systemPrompt.empty())
            fullMessage = systemPrompt + "\n\n";
        auto trimmed = TrimHistory(history);
        if (!trimmed.empty())
        {
            fullMessage += "<conversation_history>\n";
            for (auto& msg : trimmed)
            {
                // Skip the current message if it's already the last in history
                if (&msg == &trimmed.back() && msg.role == "user" && msg.content == message)
                    continue;
                fullMessage += "[" + msg.role + "]: " + msg.content + "\n\n";
            }
            fullMessage += "</conversation_history>\n\n";
        }
        fullMessage += message;

        // Write the message to a temp file as UTF-8 binary (no BOM, no newline
        // translation) and feed it via stdin redirection (<).  The old approach
        // of `type file | cmd` on Windows mangled encoding and sometimes left
        // stdin empty, causing error code 1 from the CLI.
        static std::atomic<unsigned long> inputSequence{0};
        const auto timestamp = std::chrono::system_clock::now().time_since_epoch().count();
        struct TempInput
        {
            std::string path;
            ~TempInput() { if (!path.empty()) std::remove(path.c_str()); }
        } input{"config/prompts/.cli_input_" + std::to_string(timestamp) + "_" +
                std::to_string(inputSequence++) + ".txt"};
        const auto& msgTmpPath = input.path;
        TempInput systemFile;
        if (useClaude && !useClaudeImage && !systemPrompt.empty())
        {
            systemFile.path = input.path + ".system.txt";
            std::ofstream file(systemFile.path, std::ios::binary);
            file << systemPrompt;
            file.close();
            if (!file)
            {
                resp.ok = false;
                resp.error = "Could not prepare the instructions for Claude CLI.";
                return resp;
            }
            cmd += " --system-prompt-file \"" + systemFile.path + "\"";
        }
        TempInput attachment;
        if (!useClaude && !image.empty())
        {
            attachment.path = input.path + ".jpg";
            std::ofstream file(attachment.path, std::ios::binary);
            file.write(reinterpret_cast<const char*>(image.data()), image.size());
            file.close();
            if (!file)
            {
                resp.ok = false;
                resp.error = "Could not save the screenshot for the CLI.";
                return resp;
            }
            auto options = profile.imageArgs;
            options.replace(options.find("{image}"), 7, "\"" + attachment.path + "\"");
            cmd += " " + options;
        }
        if (useCodex)
            cmd += " -";
        if (useClaudeImage)
        {
            const nlohmann::json inputEvent{
                {"type", "user"},
                {"message", {{"role", "user"}, {"content", ClaudeImageContent(fullMessage, image)}}}
            };
            fullMessage = inputEvent.dump() + "\n";
        }
        {
            std::ofstream msgF(msgTmpPath, std::ios::binary);
            msgF << fullMessage;
            msgF.close();
            if (!msgF)
            {
                resp.ok = false;
                resp.error = "Failed to write temp input file";
                spdlog::error("[AIChat] {}", resp.error);
                return resp;
            }
        }

        // Use < redirection (direct file-to-stdin, encoding-safe on all platforms)
#ifdef _WIN32
        // Use CreateProcess with CREATE_NO_WINDOW to suppress the console flash.
        // _popen spawns a visible cmd.exe window which is disruptive for a GUI app.
        std::string fullCmd = "cmd.exe /D /V:OFF /S /C \"" + cmd + " < \"" + msgTmpPath + "\" 2>&1\"";

        SECURITY_ATTRIBUTES sa = {};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE hReadPipe = nullptr, hWritePipe = nullptr;
        if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0))
        {
            resp.ok = false;
            resp.error = "Failed to create pipe for " + cliName;
            spdlog::error("[AIChat] {}", resp.error);
            return resp;
        }
        SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOA si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = hWritePipe;
        si.hStdError  = hWritePipe;
        si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION pi = {};
        BOOL launched = CreateProcessA(
            nullptr, fullCmd.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(hWritePipe);  // close write end in parent so reads will EOF

        if (!launched)
        {
            CloseHandle(hReadPipe);
            resp.ok = false;
            resp.error = "Failed to launch " + cliName;
            spdlog::error("[AIChat] {}", resp.error);
            return resp;
        }

        std::string output;
        std::array<char, 4096> buf;

        // Read CLI output with timeout to prevent indefinite blocking
        auto readFuture = std::async(std::launch::async, [&hReadPipe, &output, &buf]() {
            DWORD bytesRead = 0;
            while (ReadFile(hReadPipe, buf.data(), (DWORD)buf.size() - 1, &bytesRead, nullptr) && bytesRead > 0)
            {
                buf[bytesRead] = '\0';
                output += buf.data();
            }
        });

        if (readFuture.wait_for(std::chrono::seconds(config_.cliTimeoutSeconds)) == std::future_status::timeout)
        {
            TerminateProcess(pi.hProcess, 1);
            readFuture.wait();
            CloseHandle(hReadPipe);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            resp.ok = false;
            resp.error = cliName + " timed out after " + std::to_string(config_.cliTimeoutSeconds) + " seconds";
            spdlog::error("[AIChat] {}", resp.error);
            return resp;
        }

        readFuture.wait();
        CloseHandle(hReadPipe);
        WaitForSingleObject(pi.hProcess, 1000);
        DWORD dwExitCode = 0;
        GetExitCodeProcess(pi.hProcess, &dwExitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        int exitCode = static_cast<int>(dwExitCode);
#else
        std::string fullCmd = cmd + " < '" + msgTmpPath + "' 2>&1";
        FILE* pipe = popen(fullCmd.c_str(), "r");

        if (!pipe)
        {
            resp.ok = false;
            resp.error = "Failed to launch " + cliName;
            spdlog::error("[AIChat] {}", resp.error);
            return resp;
        }

        std::string output;
        std::array<char, 4096> buf;

        auto readFuture = std::async(std::launch::async, [&pipe, &output, &buf]() {
            while (fgets(buf.data(), (int)buf.size(), pipe))
                output += buf.data();
        });

        if (readFuture.wait_for(std::chrono::seconds(config_.cliTimeoutSeconds)) == std::future_status::timeout)
        {
            readFuture.wait();
            pclose(pipe);
            resp.ok = false;
            resp.error = cliName + " timed out after " + std::to_string(config_.cliTimeoutSeconds) + " seconds";
            spdlog::error("[AIChat] {}", resp.error);
            return resp;
        }

        readFuture.get();
        int exitCode = pclose(pipe);
#endif

        if (exitCode != 0)
        {
            resp.ok = false;
            resp.error = cliName + " exited with code " + std::to_string(exitCode) + ": " + output;
            spdlog::error("[AIChat] {}", resp.error);
        }
        else if (useCodex)
        {
            std::istringstream events(output);
            for (std::string line; std::getline(events, line);)
            {
                const auto event = nlohmann::json::parse(line, nullptr, false);
                if (!event.is_object() || event.value("type", "") != "item.completed" ||
                    !event.contains("item") || !event["item"].is_object())
                    continue;
                const auto& item = event["item"];
                if (item.value("type", "") == "agent_message")
                    resp.content = item.value("text", "");
            }
            if (resp.content.empty())
            {
                resp.ok = false;
                resp.error = "Codex CLI returned no answer.";
            }
        }
        else if (useClaudeImage)
        {
            std::istringstream events(output);
            for (std::string line; std::getline(events, line);)
            {
                const auto event = nlohmann::json::parse(line, nullptr, false);
                if (!event.is_object() || event.value("type", "") != "result")
                    continue;
                const auto result = event.find("result");
                if (result != event.end() && result->is_string())
                    resp.content = result->get<std::string>();
            }
            if (resp.content.empty())
            {
                resp.ok = false;
                resp.error = "Claude CLI returned no answer.";
            }
        }
        else
        {
            resp.content = output;
            // Trim trailing whitespace
            while (!resp.content.empty() && (resp.content.back() == '\n' || resp.content.back() == '\r'))
                resp.content.pop_back();
        }

        return resp;
    }

    ChatResponse AIChat::ParseResponse(const std::string& responseBody)
    {
        ChatResponse result;
        result.timestamp = std::time(nullptr);

        try
        {
            auto doc = nlohmann::json::parse(responseBody);

            if (doc.contains("content") && doc["content"].is_array() && !doc["content"].empty())
                result.content = doc["content"][0].value("text", "");

            if (result.content.empty())
            {
                result.ok    = false;
                result.error = "Empty response from Claude";
            }
        }
        catch (const std::exception& e)
        {
            result.ok    = false;
            result.error = std::string("Parse error: ") + e.what();
            spdlog::error("[AIChat] {}", result.error);
        }

        return result;
    }

    void AIChat::SendMessageAsync(
        const std::string& message,
        const std::vector<ChatMessage>& history,
        ThreadRegistry& threads,
        std::vector<uint8_t> image,
        bool compactReply)
    {
        auto historyCopy = history;
        const auto backend = GetBackend();

        threads.Submit([this, backend, profile = Profile(backend), message, historyCopy = std::move(historyCopy),
                        image = std::move(image), compactReply]() {
            Stopwatch sw;
            sw.Start();
            std::string instructions = systemPrompt_;
            if (compactReply)
            {
                instructions += "\n\nChat Only response format: Start immediately with the answer in "
                    "one short paragraph, ideally one or two sentences with the key terms. Add short "
                    "bullets only if they add useful steps or distinctions. After a blank line, add "
                    "one short paragraph with a reason, a detail, or an example. Avoid repeating the "
                    "answer and omit tangents. Use plain prose for the paragraphs and match the "
                    "user's language.";
            }
            auto result = backend == Backend::AnthropicApi
                ? CallApi(instructions, message, historyCopy, image)
                : CallCLI(backend, profile, instructions, message, historyCopy, image);
            sw.Stop();
            result.latencyMs = sw.ElapsedMs();
            spdlog::info("[AIChat] Response in {} (ok={}, chars={})",
                         Stopwatch::FormatElapsed(result.latencyMs), result.ok, result.content.size());
            std::lock_guard<std::mutex> lock(mutex_);
            pending_.push_back(std::move(result));
        });
    }

    std::vector<ChatMessage> AIChat::TrimHistory(const std::vector<ChatMessage>& history) const
    {
        if (config_.maxHistoryMessages <= 0 || (int)history.size() <= config_.maxHistoryMessages)
            return history;
        return std::vector<ChatMessage>(
            history.end() - config_.maxHistoryMessages, history.end());
    }

} // namespace eighty
