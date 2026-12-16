## Code Topics (coding standard, environment setup, etc.)
## Table of Contents
- [UI System](#ui-system)
- [Threading](#threading)
- [Async Patterns](#async-patterns)
- [IO: HTTP](#io-http)
- [IO: WebSockets](#io-websockets)
- [IO: ENet (UDP Feed)](#io-enet-udp-feed)
- [IO: REST API Server](#io-rest-api-server)
- [AI Chat](#ai-chat)
- [Database (DbStore ORM)](#database-dbstore-orm)
- [Environment Variables](#environment-variables)
- [Project Structure](#project-structure)
---

### UI System

Built on **SDL2 + OpenGL 3.3 + Dear ImGui** with a dockable window layout.

`SDL2App` owns the window and GL context, runs the main loop, calls `ExecutionPipeline::UpdateUI()` each frame. The `UI` class is the primary pipeline.

```cpp
// src/Entry/src/main.cpp
int main(int argc, char* argv[])
{
    auto app    = std::make_shared<SDL2App>(COMPILED_EXEC_NAME);
    auto engine = std::make_shared<Engine>(app);

    auto ui = std::make_shared<UI>(engine);
    app->AddExecutionPipeline(ui);

    app->Init(argc, argv);
    return app->Exec();
}
```

**Panel pattern**: Each panel takes a `UIContext&` (non-owning pointers to shared state) and draws into its own `ImGui::Begin/End` window.

```cpp
class DashboardPanel
{
public:
    explicit DashboardPanel(UIContext& ctx) : ctx_(ctx) {}
    void Draw(bool* open);
private:
    UIContext& ctx_;
};
```

### Threading

All concurrency goes through `ThreadRegistry`, which owns a thread pool and named worker threads.

```cpp
class ThreadRegistry
{
public:
    explicit ThreadRegistry(size_t poolSize = 0);  // default: hardware_concurrency - 2

    WorkerThread& CreateWorker(const std::string& name);
    WorkerThread*  GetWorker(const std::string& name);

    template <class F, class... Args>
    auto Submit(F&& f, Args&&... args);   // Returns std::future<T>

    template <typename Fn>
    void ParallelFor(size_t count, Fn&& fn, size_t minPerThread = 64);

    std::vector<ThreadInfo> GetStatus() const;
    void Shutdown();
};
```

**ThreadPool**: `std::condition_variable` + `std::queue<std::function<void()>>`. Workers sleep until notified.

**WorkerThread**: Named persistent thread running a function in a tight loop. Lifecycle: `Idle -> Running -> Stopping -> Stopped`.

### Async Patterns

The UI thread never blocks on I/O. Background work uses these patterns:

#### 1. MPSC Drain (Multiple Producer, Single Consumer)

Multiple pool threads push results into a mutex-guarded vector. The main thread drains once per frame.

```cpp
class AIChat {
    std::mutex                   resultsMutex_;
    std::vector<ChatResponse>    pending_;

    void SendMessageAsync(const std::string& msg);

    template <typename Fn>
    size_t DrainResults(Fn&& fn)
    {
        std::lock_guard<std::mutex> lock(resultsMutex_);
        size_t count = pending_.size();
        for (auto& r : pending_)
            fn(std::move(r));
        pending_.clear();
        return count;
    }
};
```

#### 2. Lock-Free SPSC Ring Buffer

For single-producer/single-consumer with zero contention. Uses `std::atomic` head/tail with `acquire/release` ordering.

```cpp
template <typename T, size_t Capacity>  // Capacity must be power of two
class AsyncQueue
{
    bool TryPush(T&& item);
    std::optional<T> TryPop();
    size_t DrainInto(Fn&& fn);
    size_t ApproxSize() const;
};
```

#### Pattern Summary

| Pattern | Contention | Use Case | Example |
|---------|-----------|----------|---------|
| **MPSC Drain** | Low (lock per batch) | N pool threads -> 1 UI thread | `AIChat::DrainResults` |
| **SPSC Ring Buffer** | None (lock-free) | 1 network thread -> 1 UI thread | `AsyncQueue<T, 64>` |
| **Callback Dispatch** | Minimal | WS/ENet -> main thread | `FeedClient::SetDataCallback` |
| **Mutex Shared State** | Low | Background task -> UI read | Infrequently-written data |

### IO: HTTP

`HttpClient` wraps [cpr](https://github.com/libcpr/cpr) (libcurl):

```cpp
class HttpClient
{
public:
    explicit HttpClient(ThreadRegistry& threads);

    HttpResponse Get(const std::string& url, const Headers& headers = {});
    HttpResponse Post(const std::string& url, const std::string& body, const Headers& headers = {});
    HttpResponse Put(const std::string& url, const std::string& body, const Headers& headers = {});
    HttpResponse Delete(const std::string& url, const Headers& headers = {});

    std::future<HttpResponse> GetAsync(const std::string& url);
};
```

### IO: WebSockets

`IWebSocketClient` interface with `WebSocketClient` implementation (ixwebsocket). Features: TLS/SSL, auto-reconnect with exponential backoff, per-message deflate, ping/pong.

```cpp
class IWebSocketClient
{
public:
    virtual void Connect(const WsConfig& config) = 0;
    virtual void Disconnect() = 0;
    virtual WsState GetState() const = 0;
    virtual void SendText(const std::string& message) = 0;
    virtual void SetOnMessage(MessageCallback cb) = 0;
    virtual void SetOnStateChange(StateCallback cb) = 0;
};
```

### IO: ENet (UDP Feed)

[ENet](http://enet.bespin.org/) for real-time data broadcasting over UDP between server and GUI clients.

**Protocol** -- two channels:
- **Channel 0 (Unreliable)**: Data packets -- `NetDataPacket` (binary header + topic + values)
- **Channel 1 (Reliable)**: Heartbeat, Subscribe/Unsubscribe

```cpp
// Server side
FeedServer feedServer(config);
feedServer.BroadcastData("sensor-1", {temperature, humidity, pressure});

// Client side
FeedClient feedClient(config);
feedClient.SetDataCallback([](const FeedData& data) {
    // handle incoming data
});
```

### IO: REST API Server

Embedded HTTP server via [cpp-httplib](https://github.com/yhirose/cpp-httplib), runs in its own thread.

```cpp
class HttpApiServer
{
public:
    HttpApiServer(AIChat* chat, const Config& config);
    void Start();
    void Stop();
    FeedServer& GetFeedServer();
};
```

### AI Chat

`AIChat` implements `IChatProvider` for Anthropic API and local CLI profiles.
Under **Settings > AI Backend**, choose Claude, Codex, Gemini or Custom CLI.
Use an executable name or unquoted path for **Command** and quoted options in
**Arguments**. Authenticate first and keep secrets out of plain-text settings.
The prompt and history arrive on standard input.

Custom and Gemini profiles read plain text from standard output. Codex expects
JSON events and appends the stdin marker. For file-based F10 support set
**Image arguments** to an option containing `{image}`, such as `--image {image}`.
Eighty provides a temporary JPEG path and removes the file after the call.
Claude replaces text arguments with stream JSON arguments for images.
Leave image arguments empty for a text-only CLI.

#### Desktop shortcuts and audio

- F9 cycles through Normal, Chat Only and Hidden. F4 sends the current draft.
- F10 sends the visible screen rectangle of the active window using the selected
  GDI or DXGI backend. If Eighty has focus it looks for a window behind it.
  Overlapping content can appear in the image. For a rotated output use GDI.
- F11 starts or stops speech recognition. With WASAPI and **Auto-send system
  audio** enabled, select an output or All Devices to send final transcripts to
  the selected AI provider. This includes speech from other applications.
  Hiding the window does not stop audio. Stop listening before switching calls.
- **Mostrar mis intervenciones** adds the default Windows microphone to the
  local chat only. It starts off, resets when listening stops, and excludes
  microphone turns from subsequent AI requests. This separates sources,
  not individual speakers or echoes.
- On Windows, launching with `EIGHTY_CODEX_VOICE=1` explicitly starts Chat Only,
  Codex and WASAPI output auto-send. For bilingual recognition install
  `vosk-model-small-en-us-0.15` and `vosk-model-small-es-0.42` under
  `config/models/vosk/`. The models and credentials are local dependencies.

```cpp
class IChatProvider
{
public:
    virtual std::string Name() const = 0;
    virtual bool IsAvailable() const = 0;
    virtual ChatResponse SendMessage(const std::string& message,
                                     const std::vector<ChatMessage>& history = {}) = 0;
    virtual ChatResponse SendMessageWithSystem(const std::string& message,
                                               const std::string& systemPrompt,
                                               const std::vector<ChatMessage>& history = {}) = 0;
};
```

Supports async sending with MPSC drain pattern:

```cpp
AIChat chat(http, config);
chat.SendMessageAsync("Hello!", {}, threads);

// UI thread, each frame:
chat.DrainResults([](ChatResponse&& resp) {
    // display response
});
```

System prompts can be loaded from disk using `PromptTemplate`:

```cpp
PromptTemplate tmpl("config/prompts/instructions.txt");
tmpl.Set("user", "Alice");
std::string prompt = tmpl.Render();
```

### Database (DbStore ORM)

Schema-driven CRUD for any struct mapped to SQLite. Define the schema once, get INSERT/UPDATE/DELETE/SELECT/CREATE TABLE for free.

```cpp
struct Todo {
    int64_t     id = 0;
    std::string title;
    bool        done = false;
    int64_t     createdAt = 0;
};

inline const auto kTodoSchema = db::MakeSchema<Todo>(
    "todos", &Todo::id,
    db::Col("title",      &Todo::title,     "TEXT",    "NOT NULL"),
    db::Col("done",       &Todo::done,      "INTEGER", "DEFAULT 0"),
    db::Col("created_at", &Todo::createdAt, "INTEGER", "NOT NULL")
);

db::DbStore store(dbHandle, kTodoSchema);
store.CreateTable();
int64_t id = store.Insert(todo);
auto all = store.GetAll("ORDER BY created_at DESC");
auto active = store.Where("done=?", false);
```

Migrations are versioned SQL files in `db/migrations/`, applied automatically by `MigrationRunner` at startup.

---

## Environment Variables

Copy the template and fill in your keys

```bash
ASSETS_EIGHTY=""        # Root for config/app dirs (default: cwd)
CLAUDE_API_KEY=""       # Anthropic API key (optional -- dry-run mode without it)
```

---

## Project Structure

```
src/
  CMakeLists.txt              # Top-level: EIGHTY_HEADLESS option, subdirectories
  vcpkg.json                  # Dependency manifest (vcpkg manifest mode)
  Core/
    CMakeLists.txt            # EIGHTY_CORE static library
    include/
      AI/                     # IChatProvider, AIChat, PromptTemplate
      App/                    # SDL2App, ExecutionPipeline, Engine
      Db/                     # DbStore (template ORM), MigrationRunner, Database
      Dependencies/           # Globals (cereal config), Dependency (DI container)
      Graphics/               # FrameBuffer, Shader, Renderable, GLCompat
      Http/                   # HttpClient (cpr wrapper)
      Net/                    # IWebSocketClient, WebSocketClient, UdpFeed (ENet)
      Server/                 # HttpApiServer, AppServer, IServerAction
      Threading/              # ThreadPool, ThreadRegistry, AsyncQueue, WorkerThread
      UI/                     # UI panels, UIContext, UIConstants, ChatPanel, DashboardPanel
    src/                      # Implementation files (mirrors include/ layout)
    external/imgui/           # Vendored Dear ImGui (docking branch)
  Entry/                      # GUI executable entry point
  Server/                     # Headless server executable (eighty-server)
  Tests/                      # Unit tests (gtest)
config/
  prompts/                    # AI prompt templates (instructions.txt)
dev_env/
  build.sh / build.bat        # Universal build script (--server/--tests/--all/--release/--clean)
  setup-dev.sh / setup-dev.bat # One-time dev env setup (vcpkg bootstrap)
  setup_env.sh / setup_env.bat # Environment variable templates
  seed_db.sh                  # Apply migrations + seeds to a SQLite database
  configure-server.sh         # One-time CMake configure for headless server
  build-server.sh             # Build headless server binary
db/
  migrations/                 # Versioned SQL migrations (001_create_chat_messages.sql, ...)
  seeds/                      # Sample seed data
app/                          # Runtime data dir (database, logs) -- created at runtime
```
