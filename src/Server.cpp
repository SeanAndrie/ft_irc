#include "../includes/Server.hpp"

#include <cerrno>
#include <cstring>
#include <unistd.h>
#include <stdexcept>
#include <sys/types.h>
#include <sys/socket.h>

Server::Server(void) {}

Server::Server(int port, const std::string& pass)
    : port_(port)
    , pass_(pass) {

    // * Set up and bind socket
    memset(&addr_, 0, sizeof(addr_));
    addr_.sin_family = AF_INET; // Address family (AF_INET -> IPv4)
    addr_.sin_port = htons(port_); // Port number
    addr_.sin_addr.s_addr = INADDR_ANY; // IPv4 Address (INADDR_ANY - Bind to all local IPv4 interfaces)
}

Server::Server(const Server& other)
    : port_(other.port_)
    , pass_(other.pass_) {}

Server& Server::operator=(const Server& other) {
    if (this != &other) {
        fd_ = other.fd_;
        port_ = other.port_;
        pass_ = other.pass_;
        addr_ = other.addr_;
    }
    return *this;
}

Server::~Server(void) {}

void Server::initialize(void) {
    fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ == -1)
        throw std::runtime_error("Socket error: " + std::string(strerror(errno)));

    if (bind(AF_INET, (struct sockaddr *)&addr_, sizeof(addr_)) == -1) {
        close(fd_);
        throw std::runtime_error("Bind error: " + std::string(strerror(errno)));
    }
}
