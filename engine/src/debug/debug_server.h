// Local debug command server: newline-delimited JSON over TCP on 127.0.0.1.
// Request:  {"cmd": "get", "entity": "player"}\n      Response: {"ok": true, ...}\n
// Used by tools/gamicctl.py and the MCP bridge (tools/gamic_mcp.py). See docs/DEBUG_SERVER.md.
#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace gamic {

class DebugServer
{
  public:
    ~DebugServer();
    bool start(int port, std::string* error);
    void stop();
    bool running() const { return listen_fd_ >= 0; }
    int port() const { return port_; }

    struct Request
    {
        int client;
        nlohmann::json body;
    };
    // Non-blocking: accepts new clients, reads complete lines. Malformed JSON is answered directly.
    std::vector<Request> poll();
    void reply(int client, const nlohmann::json& response);

  private:
    struct Client
    {
        int fd;
        std::string buffer;
    };
    void close_client(size_t i);

    int listen_fd_ = -1;
    int port_ = 0;
    std::vector<Client> clients_;
};

} // namespace gamic
