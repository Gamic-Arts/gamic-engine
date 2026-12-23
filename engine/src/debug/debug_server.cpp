// The debug command server: JSON lines over a local TCP socket (see debug_server.h).
#include "debug/debug_server.h"

#include "core/log.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace gamic {

bool path_inside(const std::filesystem::path& path, const std::filesystem::path& root)
{
    std::error_code error;
    const std::filesystem::path base = std::filesystem::weakly_canonical(root, error);
    const std::filesystem::path full = std::filesystem::weakly_canonical(base / path, error);
    if (error || base.empty())
    {
        return false;
    }
    const std::filesystem::path relative = full.lexically_relative(base);
    return !relative.empty() && relative != "." && *relative.begin() != "..";
}

DebugServer::~DebugServer()
{
    stop();
}

bool DebugServer::start(int port, std::string* error)
{
    stop();
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        if (error)
        {
            *error = std::string("socket: ") + std::strerror(errno);
        }
        return false;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // local only
    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 || listen(fd, 8) < 0)
    {
        if (error)
        {
            *error = "cannot listen on 127.0.0.1:" + std::to_string(port) + ": " + std::strerror(errno);
        }
        close(fd);
        return false;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    socklen_t size = sizeof(addr);
    getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &size);
    listen_fd_ = fd;
    port_ = ntohs(addr.sin_port);
    GAMIC_INFO("debug", "debug server listening on 127.0.0.1:%d (tools/gamicctl.py, docs/DEBUG_SERVER.md)",
               port_);
    return true;
}

void DebugServer::stop()
{
    for (auto& client : clients_)
    {
        close(client.fd);
    }
    clients_.clear();
    if (listen_fd_ >= 0)
    {
        close(listen_fd_);
    }
    listen_fd_ = -1;
}

void DebugServer::close_client(size_t index)
{
    close(clients_[index].fd);
    clients_.erase(clients_.begin() + static_cast<std::ptrdiff_t>(index));
}

std::vector<DebugServer::Request> DebugServer::poll()
{
    std::vector<Request> requests;
    if (listen_fd_ < 0)
    {
        return requests;
    }
    accept_clients();
    for (size_t i = 0; i < clients_.size();)
    {
        const bool closed = clients_[i].rejected || !receive(clients_[i]);
        const size_t before = requests.size();
        take_lines(clients_[i], requests);
        // a client that sent its last request and hung up still gets its answers before it's dropped
        if (closed && requests.size() == before)
        {
            close_client(i);
        }
        else
        {
            ++i;
        }
    }
    return requests;
}

void DebugServer::accept_clients()
{
    for (;;)
    {
        const int client_fd = accept(listen_fd_, nullptr, nullptr);
        if (client_fd < 0)
        {
            break;
        }
        fcntl(client_fd, F_SETFL, fcntl(client_fd, F_GETFL) | O_NONBLOCK);
        int one = 1;
        setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE // Apple; elsewhere send() uses MSG_NOSIGNAL
        setsockopt(client_fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
        clients_.push_back({client_fd, {}});
    }
}

bool DebugServer::receive(Client& client)
{
    char chunk[4096];
    for (;;)
    {
        const ssize_t received = recv(client.fd, chunk, sizeof(chunk), 0);
        if (received > 0)
        {
            client.buffer.append(chunk, static_cast<size_t>(received));
            continue;
        }
        return received != 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    }
}

void DebugServer::take_lines(Client& client, std::vector<Request>& requests)
{
    std::string& pending = client.buffer;
    size_t newline = 0;
    while ((newline = pending.find('\n')) != std::string::npos)
    {
        const std::string line = pending.substr(0, newline);
        pending.erase(0, newline + 1);
        if (line.find_first_not_of(" \t\r") == std::string::npos)
        {
            continue;
        }
        nlohmann::json request = nlohmann::json::parse(line, nullptr, false);
        if (request.is_discarded() || !request.is_object())
        {
            // Not one of our clients: drop everything else it sent. A web page's request has its method and
            // headers first, and a body that could look like a command.
            reply(client.fd,
                  {{"ok", false}, {"error", "request must be a JSON object on one line; connection closed"}});
            client.rejected = true;
            pending.clear();
            return;
        }
        else
        {
            requests.push_back({client.fd, std::move(request)});
        }
    }
}

void DebugServer::reply(int client, const nlohmann::json& response)
{
    std::string text = response.dump() + "\n";
    size_t sent = 0;
    int spins = 0;
    while (sent < text.size() && spins < 100000)
    {
#ifdef MSG_NOSIGNAL
        ssize_t written = send(client, text.data() + sent, text.size() - sent, MSG_NOSIGNAL);
#else
        ssize_t written = send(client, text.data() + sent, text.size() - sent, 0);
#endif
        if (written > 0)
        {
            sent += static_cast<size_t>(written);
        }
        else if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            ++spins;
        }
        else
        {
            break;
        }
    }
}

} // namespace gamic
