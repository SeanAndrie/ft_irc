#include "../includes/Server.hpp"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <iostream>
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
    , status_(UNBOUND) {}

Server::~Server(void) {
    for (std::map<int, Client*>::iterator it = clients_.begin(); it != clients_.end(); ++it)
        delete it->second;
    clients_.clear();
    if (fd_ != -1)
        ::close(fd_);
}

void Server::init(void) {
    if (status_ == LISTENING)
        throw std::runtime_error("Server: already initialized.");

    socket();
    bind();
    listen();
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
        throw std::runtime_error("Server: socket: " + std::string(strerror(errno)));

    // Get the current flags of the socket file descriptor
    int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags == -1)
        throw std::runtime_error("Server: socket(F_GETFL): " + std::string(strerror(errno)));

    // Set as non-blocking to current flags of socket file descriptor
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
    // SOMAXCONN defines the maximum length of the *socket listen queue*,
    // which is a buffer managed by the OS that holds incoming connection requests
    if (::listen(fd_, SOMAXCONN) == -1)
        throw std::runtime_error("Server: listen: " + std::string(strerror(errno)));

    status_ = LISTENING;

    std::cout << "\nServer is running on port " << port_ << std::endl;
    std::cout << "Listening for connections..." << std::endl;
}

void Server::handleClientConn(void) {
    struct sockaddr_in addr;
    socklen_t addrLen = sizeof(addr);

    // When we call `::accept` on a listening socket, it takes the
    // next completed connection off the kernel's accept queue and
    // returns a new file descriptor for that client
    int fd = ::accept(fd_, (struct sockaddr *)&addr, &addrLen);
    if (fd == -1) {
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return ;
        throw std::runtime_error("Server: Client Connection: " + std::string(strerror(errno)));
    }

    // We set the client file descriptor to non-blocking as well so that
    // `::recv` calls never block the single-threaded event loop while
    // waiting for that from the client
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags == -1) {
        ::close(fd);
        throw std::runtime_error("Server: client connect: " + std::string(strerror(errno)));
    }
    if (::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        ::close(fd);
        throw std::runtime_error("Server: client connect: " + std::string(strerror(errno)));
    }

    Client* cli = new Client(fd);
    clients_[fd] = cli;
    pfds_.push_back((struct pollfd){fd, POLLIN, 0});

    std::cout << "New client connected with fd: " << fd << std::endl;
}

void Server::removeClient(int fd) {
    if (fd == fd_)
        return ;

    std::map<int, Client*>::iterator mIt = clients_.find(fd);
    if (mIt != clients_.end()) {
        delete mIt->second;
        clients_.erase(mIt);
    }

    ::close(fd);
    std::vector<struct pollfd>::iterator pIt = pfds_.begin();
    for (; pIt != pfds_.end(); pIt++) {
        if (pIt->fd == fd) {
            pfds_.erase(pIt);
            break ;
        }
    }
}

/*
** TODO: [P1] Turn raw message into tokens
**            - Skip leading colon
**            - Split everything before trailing colon
**              If none, split normally
**
** TODO: [P2] Handle Commands (PASS, NICK, USER, QUIT) for now
**            - Take tokens and normalize to uppercase
**            - Pre-registration: Only PASS, NICK, and USER are allowed
**
**             NOTE: Might be good to have a handler function for each command
**             NOTE: outBuffer CMD error format: ":ft_irc 461 <nick / * (if no nick)> <CMD> :<ERRMSG>\r\n"
**             NOTE: If not enough params or invalid param, append CMD error to outBuffer.
**             NOTE: Nicknames are case-insensitive (foo == FOO == Foo)
**
**            | CODE      | NAME                 | MEANING                                                              |
**            |-----------|----------------------|----------------------------------------------------------------------|
**            | 001       | RPL_WELCOME          | Registration was successful,, welcome to the network                 |
**            | 002 - 004 | Various info replies | Server info (host, version, user modes, etc.) sent post-registration |
**            | 421       | ERR_UNKNOWNCOMMAND   | The command sent isn't recognized by the server                      |
**            | 431       | ERR_NONNICKNAMEGIVEN | No nickname was provided for `NICK`                                  |
**            | 433       | ERR_NICKNAMEINUSE    | Nickname is already in use                                           |
**            | 451       | ERR_NOTREGISTERED    | You tried to run a command before completing registration            |
**            | 461       | ERR_NEEDMOREPARAMS   | The command was sent to too few parameters                           |
**            | 464       | ERR_PASSWDMISMATCH   | The password sent with `PASS` doesn't match the server's password    |
**
**              - PASS <pass> : * Validate against Server pass_
**                              * Otherwise, setPassFlag() and return;
**
**              - NICK <nick> : * Check for nick collisions (add isNickInUse()?)
**                              * setNickName(<nick>)
**                              * setNickFlag()
**                              * Append ":ft_irc 001 <nick> :Welcome to the ft_irc Network\r\n" to outBuffer
**
**              - USER <username> <mode> <unused>:<realname> :
**                              * setUserName(<username>)
**                              * <mode> and <unused> can be completely ignored
**                              * setRealName(<realname>)
**                              * setUserFlag()
**                              * Append ":ft_irc 001 <nick> :Welcome to the ft_irc Network\r\n" to outBuffer
**
**              - QUIT <optional: reason> :
**                              * Parse reason if given. Otherwise, set as "Client quit"
**                              * Append "ERROR :Closing link: (<nick>) [Quit: <reason>]\r\n" to outBuffer
**                              * Push client fd to toRemove
**
** TODO: [P3] Handle Writing to Client outBuffer
*/

void Server::processMessages(Client* cli, std::vector<int>& toRemove) {
    (void)toRemove;
    if (!cli)
        return ;

    // IRC messages are delimited by a CR-LF pair (\r\n)
    std::string& in = cli->getInBuffer();
    while (true) {
        std::size_t crlf = in.find("\r\n");
        if (crlf == std::string::npos)
            break ;

        // No message, consume CR-LF
        if (crlf == 0) {
            in.erase(0, 2); continue ;
        }

        std::string raw;

        // If greater than BUFFER_SIZE, truncate to BUFFER_SIZE - 2
        if (crlf > 510) {
            raw = in.substr(0, 510);
            in.erase(0, crlf + 2);
        } else {
            raw = in.substr(0, crlf);
            in.erase(0, crlf + 2);
        }

        // DEBUG
        std::cout << "[MSG fd" << cli->getFildes() << "]" << raw << std::endl;

        // handleCommand(cli, raw, toRemove);
    }
}

void Server::handleClientRead(int fd, std::vector<int>& toRemove) {
    char buff[512];
    ssize_t bytes = 0; // No. of bytes read from the client's inBuffer

    // Find fd entry in the client map.
    // If not found, push fd to toRemove
    std::map<int, Client*>::iterator it = clients_.find(fd);
    if (it == clients_.end()) {
        toRemove.push_back(fd);
        return ;
    }

    Client* cli = it->second;
    while ((bytes = recv(fd, buff, sizeof(buff), 0)) > 0) {

        // DEBUGGING
        std::cout << "[RECV fd" << fd << "] ";
        for (ssize_t i = 0; i < bytes; i++) {
            if (buff[i] == '\r') {
                std::cout << "\\r";
            } else if (buff[i] == '\n') {
                std::cout << "\n";
            } else {
                std::cout << buff[i];
            }
        }
        std::cout << std::endl;

        cli->appendInBuffer(std::string(buff, bytes));
    }

    // No messages
    if (bytes == 0) {
        toRemove.push_back(fd);
        return ;
    }
    if (bytes == -1) {

        // EAGAIN and EWOULDBLOCK essentially mean the same thing,
        // that a non-blocking operation could not finish because it would have to wait
        // for some data. In this case, we're using it as a signal that we've read everything
        // from the socket's receive buffer.
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            processMessages(cli, toRemove);
            return ;
        }
        toRemove.push_back(fd);
        return ;
    }

    processMessages(cli, toRemove);
}

void Server::handleClientWrite(int fd, std::vector<int>& toRemove) {
    std::map<int, Client*>::iterator it = clients_.find(fd);
    if (it == clients_.end()) {
        toRemove.push_back(fd);
        return ;
    }

    Client* cli = it->second;
    std::string& out = cli->getOutBuffer();
    if (out.empty()) {
        std::vector<struct pollfd>::iterator pit = pfds_.begin();
        for (; pit != pfds_.end(); pit++) {
            if (pit->fd == fd) {
                pit->events &= ~POLLOUT;
                break ;
            }
        }
        return ;
    }

    ssize_t sent = ::send(fd, out.c_str(), out.size(), 0);
    if (sent == -1) {

        // Nothing to send, try again later
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return ;
        toRemove.push_back(fd);
        return ;
    }

    // Drain outBuffer and stop watching for POLLOUT
    out.erase(0, sent);
    if (out.empty()) {
        std::vector<struct pollfd>::iterator pit = pfds_.begin();
        for (; pit != pfds_.end(); pit++) {
            pit->events &= ~POLLOUT;
            break ;
        }
    }
}

void Server::start(void) {
    if (status_ != LISTENING)
        throw std::runtime_error("Server: not initialized.");

    // Push listening socket to poll fd vector to allow us
    // to check for new client connections. Otherwise,
    // if poll_i is not the listening socket, read client data
    pfds_.push_back((struct pollfd){fd_, POLLIN, 0});

    while (true) {
        // poll timeout = -1 blocks until an event occurs or until
        // the call is interrupted
        if (::poll(&pfds_[0], pfds_.size(), -1) == -1) {
            if (errno == EINTR)
                continue ;
            throw std::runtime_error("Server: poll: " + std::string(strerror(errno)));
        }

        std::vector<int> toRemove;
        for (std::size_t i = 0; i < pfds_.size(); i++) {
            if (pfds_[i].revents == 0)
                continue ;
            if (pfds_[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                if (pfds_[i].fd != fd_)
                    toRemove.push_back(pfds_[i].fd);
                continue ;
            }
            if (pfds_[i].revents & POLLIN) {
                if (pfds_[i].fd == fd_)
                    handleClientConn();
                else
                    handleClientRead(pfds_[i].fd, toRemove);
            }
            if (pfds_[i].revents & POLLOUT) {
                if (pfds_[i].fd != fd_)
                    handleClientWrite(pfds_[i].fd, toRemove);
            }
        }

        for (std::size_t i = 0; i < toRemove.size(); i++)
            removeClient(toRemove[i]);
    }
}
