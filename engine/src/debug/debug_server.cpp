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
    listen_fd_ = fd;
    port_ = port;
    GAMIC_INFO("debug", "debug server listening on 127.0.0.1:%d (tools/gamicctl.py, docs/DEBUG_SERVER.md)",
               port);
    return true;
}

void DebugServer::stop()
{
    for (auto& c : clients_)
    {
        close(c.fd);
    }
    clients_.clear();
    if (listen_fd_ >= 0)
    {
        close(listen_fd_);
    }
    listen_fd_ = -1;
}

void DebugServer::close_client(size_t i)
{
    close(clients_[i].fd);
    clients_.erase(clients_.begin() + static_cast<std::ptrdiff_t>(i));
}

std::vector<DebugServer::Request> DebugServer::poll()
{
    std::vector<Request> out;
    if (listen_fd_ < 0)
    {
        return out;
    }
    for (;;)
    {
        int c = accept(listen_fd_, nullptr, nullptr);
        if (c < 0)
        {
            break;
        }
        fcntl(c, F_SETFL, fcntl(c, F_GETFL) | O_NONBLOCK);
        int one = 1;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE // Apple; elsewhere send() uses MSG_NOSIGNAL
        setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
        clients_.push_back({c, {}});
    }
    for (size_t i = 0; i < clients_.size();)
    {
        char buf[4096];
        bool closed = false;
        for (;;)
        {
            ssize_t n = recv(clients_[i].fd, buf, sizeof(buf), 0);
            if (n > 0)
            {
                clients_[i].buffer.append(buf, static_cast<size_t>(n));
            }
            else
            {
                if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
                {
                    closed = true;
                }
                break;
            }
        }
        std::string& b = clients_[i].buffer;
        size_t nl;
        while ((nl = b.find('\n')) != std::string::npos)
        {
            std::string line = b.substr(0, nl);
            b.erase(0, nl + 1);
            if (line.find_first_not_of(" \t\r") == std::string::npos)
            {
                continue;
            }
            nlohmann::json j = nlohmann::json::parse(line, nullptr, false);
            if (j.is_discarded() || !j.is_object())
            {
                reply(clients_[i].fd,
                      {{"ok", false}, {"error", "request must be a JSON object on one line"}});
            }
            else
            {
                out.push_back({clients_[i].fd, std::move(j)});
            }
        }
        if (closed && out.empty())
        {
            close_client(i);
        }
        else
        {
            ++i;
        }
    }
    return out;
}

void DebugServer::reply(int client, const nlohmann::json& response)
{
    std::string s = response.dump() + "\n";
    size_t off = 0;
    int spins = 0;
    while (off < s.size() && spins < 100000)
    {
#ifdef MSG_NOSIGNAL
        ssize_t n = send(client, s.data() + off, s.size() - off, MSG_NOSIGNAL);
#else
        ssize_t n = send(client, s.data() + off, s.size() - off, 0);
#endif
        if (n > 0)
        {
            off += static_cast<size_t>(n);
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
