// WebSocket client connections for games (text frames; GamicEngineAPI ws_*). Backends: NSURLSession on
// Apple platforms (ws:// and wss://), the browser's WebSocket under Emscripten. Messages arrive on
// backend threads and wait in a per-connection inbox until the game reads them on the main thread.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace gamic {

enum class WsStatus : uint32_t
{
    Connecting = 0,
    Open = 1,
    Closed = 2
};

struct WsConnection
{
    uint32_t id = 0;
    std::string url;
    std::atomic<uint32_t> status{static_cast<uint32_t>(WsStatus::Connecting)};
    std::mutex mutex;
    std::deque<std::string> inbox; // guarded by mutex
    std::string error;             // guarded by mutex; why it closed, if it failed
    void* backend = nullptr;       // platform handle (owned by the backend)

    void push(std::string message);
    void fail(std::string why);
};

class WebSockets
{
  public:
    WebSockets() = default;
    ~WebSockets();
    WebSockets(const WebSockets&) = delete;
    WebSockets& operator=(const WebSockets&) = delete;

    uint32_t open(const std::string& url); // 0 (logged) for a URL that is not ws:// or wss://
    WsStatus status(uint32_t id);
    bool send(uint32_t id, std::string_view text);
    // Copies the oldest waiting message into out (NUL-terminated when it fits) and returns its size;
    // 0 when nothing is waiting. A message larger than cap stays queued and its size is returned.
    uint32_t receive(uint32_t id, char* out, uint32_t cap);
    void close(uint32_t id);
    void close_all();
    size_t count() const { return conns_.size(); }

  private:
    std::shared_ptr<WsConnection> find(uint32_t id);
    std::map<uint32_t, std::shared_ptr<WsConnection>> conns_;
    uint32_t next_ = 1;
};

// Backend hooks (websocket_apple.mm, websocket.cpp for Emscripten and the no-op fallback).
void ws_backend_start(const std::shared_ptr<WsConnection>& c);
bool ws_backend_send(WsConnection& c, std::string_view text);
void ws_backend_close(WsConnection& c);

} // namespace gamic
