#include "../includes/Server.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <stdexcept>
#include <sys/types.h>
#include <sys/socket.h>

/*
** Socket
** ------
** A socket is a software abstraction that acts as an
** *endpoint* for bidrectional communication between processes.
**
** TCP (Transmission Control Protocol)
** -----------------------------------
** A core network protocol that ensures reliable, ordered, and
** error-checked delivery of data between applications over an
** IP network.
*/

Server::Server(void)
    : port_(0)
    , pass_("")
    , fd_(-1)
    , addr_()
    , status_(UNBOUND) {}

Server::Server(int port, const std::string& pass)
    : port_(port)
    , pass_(pass)
    , fd_(-1)
    , addr_()
    , status_(UNBOUND) {
}

Server::~Server(void) {
    ::close(fd_);
}

void Server::socket(void) {
    // Creates a TCP socket with IPv4 as our domain (SOCK_STREAM -> TCP)
    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ == -1)
        throw std::runtime_error("Server: socket: " + std::string(strerror(errno)));

    // Set socket configuration to forcibly bind to a port that is still tied up
    // in temporary `TIME_WAIT` state by an old connection
    int yes = 1;
    if (::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) == -1)
        throw std::runtime_error("Server::socket: " + std::string(strerror(errno)));

    // Get the current flags of the socket file descriptor
    int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags == -1)
        throw std::runtime_error("socket(F_GETFL): " + std::string(strerror(errno)));

    // Set non-blocking flag to current flags of socket file descriptor
    if (::fcntl(fd_, F_SETFL, flags | O_NONBLOCK) == -1)
        throw std::runtime_error("Server: socket(F_SETFL): " + std::string(strerror(errno)));
}

void Server::bind(void) {
    memset(&addr_, 0, sizeof(addr_));

    addr_.sin_family = AF_INET;         // Address family (AF_INET -> IPv4)
    addr_.sin_port = htons(port_);      // Port number (`htons` converts the network port to host byte order to network byte order)
    addr_.sin_addr.s_addr = INADDR_ANY; // IPv4 Address (INADDR_ANY - Bind to all local IPv4 interfaces)

    if (::bind(fd_, (struct sockaddr *)&addr_, sizeof(addr_)) == -1)
        throw std::runtime_error("Server: bind: " + std::string(strerror(errno)));

    status_ = BOUND;
}

void Server::listen(void) {
    if (::listen(fd_, SOMAXCONN) == -1)
        throw std::runtime_error("Server: listen: " + std::string(strerror(errno)));

    status_ = LISTENING;
}

void Server::init(void) {
    socket();
    bind();
    listen();
}
