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
    auto c = std::make_shared<WsConnection>();
    c->id = next_++;
    c->url = url;
    conns_[c->id] = c;
    GAMIC_INFO("net", "ws %u: connecting to %s", c->id, url.c_str());
    ws_backend_start(c);
    return c->id;
}

std::shared_ptr<WsConnection> WebSockets::find(uint32_t id)
{
    auto it = conns_.find(id);
    return it == conns_.end() ? nullptr : it->second;
}

WsStatus WebSockets::status(uint32_t id)
{
    auto c = find(id);
    return c ? static_cast<WsStatus>(c->status.load()) : WsStatus::Closed;
}

bool WebSockets::send(uint32_t id, std::string_view text)
{
    auto c = find(id);
    if (!c || c->status != static_cast<uint32_t>(WsStatus::Open))
    {
        return false;
    }
    return ws_backend_send(*c, text);
}

uint32_t WebSockets::receive(uint32_t id, char* out, uint32_t cap)
{
    auto c = find(id);
    if (!c)
    {
        return 0;
    }
    std::lock_guard lock(c->mutex);
    if (c->inbox.empty())
    {
        return 0;
    }
    const std::string& m = c->inbox.front();
    auto size = static_cast<uint32_t>(m.size());
    if (!out || size >= cap)
    {
        return size == 0 ? 1 : size; // too small: keep it, report the size (an empty message counts as 1)
    }
    std::memcpy(out, m.data(), size);
    out[size] = 0;
    c->inbox.pop_front();
    return size == 0 ? 1 : size;
}

void WebSockets::close(uint32_t id)
{
    auto c = find(id);
    if (!c)
    {
        return;
    }
    ws_backend_close(*c);
    c->status = static_cast<uint32_t>(WsStatus::Closed);
    conns_.erase(id);
}

void WebSockets::close_all()
{
    for (auto& [id, c] : conns_)
    {
        ws_backend_close(*c);
        c->status = static_cast<uint32_t>(WsStatus::Closed);
    }
    conns_.clear();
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
EM_BOOL on_message(int, const EmscriptenWebSocketMessageEvent* e, void* user)
{
    auto* c = static_cast<WsConnection*>(user);
    if (e->isText)
    {
        c->push(std::string(reinterpret_cast<const char*>(e->data), e->numBytes ? e->numBytes - 1 : 0));
    }
    else
    {
        c->push(std::string(reinterpret_cast<const char*>(e->data), e->numBytes));
    }
    return EM_TRUE;
}
EM_BOOL on_close(int, const EmscriptenWebSocketCloseEvent* e, void* user)
{
    static_cast<WsConnection*>(user)->fail("closed (code " + std::to_string(e->code) + ")");
    return EM_TRUE;
}
EM_BOOL on_error(int, const EmscriptenWebSocketErrorEvent*, void* user)
{
    static_cast<WsConnection*>(user)->fail("connection error");
    return EM_TRUE;
}
} // namespace

void ws_backend_start(const std::shared_ptr<WsConnection>& c)
{
    if (!emscripten_websocket_is_supported())
    {
        c->fail("WebSockets are not supported here");
        return;
    }
    EmscriptenWebSocketCreateAttributes attr;
    emscripten_websocket_init_create_attributes(&attr);
    attr.url = c->url.c_str();
    EMSCRIPTEN_WEBSOCKET_T ws = emscripten_websocket_new(&attr);
    if (ws <= 0)
    {
        c->fail("could not create the socket");
        return;
    }
    c->backend = reinterpret_cast<void*>(static_cast<intptr_t>(ws));
    emscripten_websocket_set_onopen_callback(ws, c.get(), on_open);
    emscripten_websocket_set_onmessage_callback(ws, c.get(), on_message);
    emscripten_websocket_set_onclose_callback(ws, c.get(), on_close);
    emscripten_websocket_set_onerror_callback(ws, c.get(), on_error);
}

bool ws_backend_send(WsConnection& c, std::string_view text)
{
    if (!c.backend)
    {
        return false;
    }
    std::string s(text);
    return emscripten_websocket_send_utf8_text(
               static_cast<EMSCRIPTEN_WEBSOCKET_T>(reinterpret_cast<intptr_t>(c.backend)), s.c_str()) ==
           EMSCRIPTEN_RESULT_SUCCESS;
}

void ws_backend_close(WsConnection& c)
{
    if (!c.backend)
    {
        return;
    }
    auto ws = static_cast<EMSCRIPTEN_WEBSOCKET_T>(reinterpret_cast<intptr_t>(c.backend));
    emscripten_websocket_close(ws, 1000, "bye");
    emscripten_websocket_delete(ws);
    c.backend = nullptr;
}

#elif !defined(__APPLE__)

void ws_backend_start(const std::shared_ptr<WsConnection>& c)
{
    c->fail("WebSockets are not available on this platform yet (Apple and the browser have backends)");
}
bool ws_backend_send(WsConnection&, std::string_view)
{
    return false;
}
void ws_backend_close(WsConnection&)
{}

#endif

} // namespace gamic
