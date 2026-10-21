#include "../includes/Server.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <stdexcept>
#include <sys/types.h>
#include <sys/socket.h>

Server::Server(void)
    : port_(0)
    , pass_("")
    , fd_(-1)
    , status_(UNBOUND) {}

Server::Server(int port, const std::string& pass)
    : port_(port)
    , pass_(pass)
    , fd_(-1)
    , status_(UNBOUND) {
}

Server::~Server(void) {
    ::close(fd_);
}

void Server::socket(void) {
    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ == -1)
        throw std::runtime_error("socket: " + std::string(strerror(errno)));

    int yes = 1;
    if (::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) == -1)
        throw std::runtime_error("socket: " + std::string(strerror(errno)));

    int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags == -1)
        throw std::runtime_error("socket(F_GETFL): " + std::string(strerror(errno)));
    if (::fcntl(fd_, F_SETFL, flags | O_NONBLOCK) == -1)
        throw std::runtime_error("socket(F_SETFL): " + std::string(strerror(errno)));
}

void Server::bind(void) {
    memset(&addr_, 0, sizeof(addr_));
    addr_.sin_family = AF_INET; // Address family (AF_INET -> IPv4)
    addr_.sin_port = htons(port_); // Port number
    addr_.sin_addr.s_addr = INADDR_ANY; // IPv4 Address (INADDR_ANY - Bind to all local IPv4 interfaces)

    if (::bind(fd_, (struct sockaddr *)&addr_, sizeof(addr_)) == -1)
        throw std::runtime_error("bind: " + std::string(strerror(errno)));

    status_ = BOUND;
}

void Server::listen(void) {
    if (::listen(fd_, SOMAXCONN) == -1)
        throw std::runtime_error("listen: " + std::string(strerror(errno)));

    status_ = LISTENING;
}

void Server::init(void) {
    socket();
    bind();
    listen();
}
