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

    // Listens on 127.0.0.1:port (local connections only). Returns false with the reason in *error.
    bool start(int port, std::string* error);

    // Closes every connection and stops listening.
    void stop();
    bool running() const { return listen_fd_ >= 0; }
    int port() const { return port_; }

    struct Request
    {
        int client;
        nlohmann::json body;
    };
    // Accepts new clients and returns the complete request lines received since the last call, without
    // blocking. A line that isn't a JSON object is answered with an error directly.
    std::vector<Request> poll();

    // Sends one response line to a client.
    void reply(int client, const nlohmann::json& response);

private:
    struct Client
    {
        int fd;
        std::string buffer;
    };
    void accept_clients();
    // Reads what a client sent into its buffer. Returns false when the client has disconnected.
    bool receive(Client& client);
    // Moves the complete lines out of a client's buffer, as requests.
    void take_lines(Client& client, std::vector<Request>& requests);
    void close_client(size_t index);

    int listen_fd_ = -1;
    int port_ = 0;
    std::vector<Client> clients_;
};

} // namespace gamic
