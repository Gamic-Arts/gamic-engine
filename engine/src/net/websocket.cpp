// WebSocket connections: the shared inbox/bookkeeping, plus the Emscripten backend and a fallback for
// platforms without one (the Apple backend is websocket_apple.mm).
#include "net/websocket.h"

#include "core/log.h"

#include <cstring>

#ifdef __EMSCRIPTEN__
#include <emscripten/websocket.h>
#endif

namespace gamic {

void WsConnection::push(std::string message)
{
    std::lock_guard lock(mutex);
    inbox.push_back(std::move(message));
}

void WsConnection::fail(std::string why)
{
    {
        std::lock_guard lock(mutex);
        if (error.empty())
        {
            error = std::move(why);
        }
    }
    status = static_cast<uint32_t>(WsStatus::Closed);
}

WebSockets::~WebSockets()
{
    close_all();
}

uint32_t WebSockets::open(const std::string& url)
{
    if (url.rfind("ws://", 0) != 0 && url.rfind("wss://", 0) != 0)
    {
        GAMIC_ERROR("net", "ws_open: \"%s\" is not a WebSocket URL (use ws://host:port/path or wss://...)",
                    url.c_str());
        return 0;
    }
    auto connection = std::make_shared<WsConnection>();
    connection->id = next_id_++;
    connection->url = url;
    connections_[connection->id] = connection;
    GAMIC_INFO("net", "ws %u: connecting to %s", connection->id, url.c_str());
    ws_backend_start(connection);
    return connection->id;
}

std::shared_ptr<WsConnection> WebSockets::find(uint32_t id)
{
    auto it = connections_.find(id);
    return it == connections_.end() ? nullptr : it->second;
}

WsStatus WebSockets::status(uint32_t id)
{
    auto connection = find(id);
    return connection ? static_cast<WsStatus>(connection->status.load()) : WsStatus::Closed;
}

bool WebSockets::send(uint32_t id, std::string_view text)
{
    auto connection = find(id);
    if (!connection || connection->status != static_cast<uint32_t>(WsStatus::Open))
    {
        return false;
    }
    return ws_backend_send(*connection, text);
}

uint32_t WebSockets::receive(uint32_t id, char* out, uint32_t capacity)
{
    auto connection = find(id);
    if (!connection)
    {
        return 0;
    }
    std::lock_guard lock(connection->mutex);
    if (connection->inbox.empty())
    {
        return 0;
    }
    const std::string& message = connection->inbox.front();
    auto size = static_cast<uint32_t>(message.size());
    if (!out || size >= capacity)
    {
        return size == 0 ? 1 : size; // too small: keep it, report the size (an empty message counts as 1)
    }
    std::memcpy(out, message.data(), size);
    out[size] = 0;
    connection->inbox.pop_front();
    return size == 0 ? 1 : size;
}

void WebSockets::close(uint32_t id)
{
    auto connection = find(id);
    if (!connection)
    {
        return;
    }
    ws_backend_close(*connection);
    connection->status = static_cast<uint32_t>(WsStatus::Closed);
    connections_.erase(id);
}

void WebSockets::close_all()
{
    for (auto& [id, connection] : connections_)
    {
        ws_backend_close(*connection);
        connection->status = static_cast<uint32_t>(WsStatus::Closed);
    }
    connections_.clear();
}

#if defined(__EMSCRIPTEN__)

namespace {
// The browser calls back on the main thread; userData is the connection, kept alive by the map entry
// (the backend handle is deleted before the entry goes).
EM_BOOL on_open(int, const EmscriptenWebSocketOpenEvent*, void* user)
{
    static_cast<WsConnection*>(user)->status = static_cast<uint32_t>(WsStatus::Open);
    return EM_TRUE;
}
EM_BOOL on_message(int, const EmscriptenWebSocketMessageEvent* event, void* user)
{
    auto* connection = static_cast<WsConnection*>(user);
    if (event->isText)
    {
        connection->push(std::string(reinterpret_cast<const char*>(event->data),
                                     event->numBytes ? event->numBytes - 1 : 0));
    }
    else
    {
        connection->push(std::string(reinterpret_cast<const char*>(event->data), event->numBytes));
    }
    return EM_TRUE;
}
EM_BOOL on_close(int, const EmscriptenWebSocketCloseEvent* event, void* user)
{
    static_cast<WsConnection*>(user)->fail("closed (code " + std::to_string(event->code) + ")");
    return EM_TRUE;
}
EM_BOOL on_error(int, const EmscriptenWebSocketErrorEvent*, void* user)
{
    static_cast<WsConnection*>(user)->fail("connection error");
    return EM_TRUE;
}
} // namespace

void ws_backend_start(const std::shared_ptr<WsConnection>& connection)
{
    if (!emscripten_websocket_is_supported())
    {
        connection->fail("WebSockets are not supported here");
        return;
    }
    EmscriptenWebSocketCreateAttributes attributes;
    emscripten_websocket_init_create_attributes(&attributes);
    attributes.url = connection->url.c_str();
    EMSCRIPTEN_WEBSOCKET_T socket = emscripten_websocket_new(&attributes);
    if (socket <= 0)
    {
        connection->fail("could not create the socket");
        return;
    }
    connection->backend = reinterpret_cast<void*>(static_cast<intptr_t>(socket));
    emscripten_websocket_set_onopen_callback(socket, connection.get(), on_open);
    emscripten_websocket_set_onmessage_callback(socket, connection.get(), on_message);
    emscripten_websocket_set_onclose_callback(socket, connection.get(), on_close);
    emscripten_websocket_set_onerror_callback(socket, connection.get(), on_error);
}

bool ws_backend_send(WsConnection& connection, std::string_view text)
{
    if (!connection.backend)
    {
        return false;
    }
    std::string message(text);
    return emscripten_websocket_send_utf8_text(
               static_cast<EMSCRIPTEN_WEBSOCKET_T>(reinterpret_cast<intptr_t>(connection.backend)),
               message.c_str()) == EMSCRIPTEN_RESULT_SUCCESS;
}

void ws_backend_close(WsConnection& connection)
{
    if (!connection.backend)
    {
        return;
    }
    auto socket = static_cast<EMSCRIPTEN_WEBSOCKET_T>(reinterpret_cast<intptr_t>(connection.backend));
    emscripten_websocket_close(socket, 1000, "bye");
    emscripten_websocket_delete(socket);
    connection.backend = nullptr;
}

#elif !defined(__APPLE__)

void ws_backend_start(const std::shared_ptr<WsConnection>& connection)
{
    connection->fail(
        "WebSockets are not available on this platform yet (Apple and the browser have backends)");
}
bool ws_backend_send(WsConnection&, std::string_view)
{
    return false;
}
void ws_backend_close(WsConnection&)
{}

#endif

} // namespace gamic
