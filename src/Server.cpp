#include "../includes/Server.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sstream>
#include <iostream>
#include <stdexcept>
#include <arpa/inet.h>
#include <sys/types.h>
#include <sys/socket.h>

#ifndef MSG_NOSIGNAL
# define MSG_NOSIGNAL 0
#endif

namespace {

const std::size_t MAX_IN_BUFFER = 8192;
const std::size_t MAX_OUT_BUFFER = 65536;
const std::size_t MAX_LINE = 510;

bool isPreRegistrationCommand(const std::string& cmd) {
    return cmd == "PASS" || cmd == "NICK" || cmd == "USER" || cmd == "QUIT"
        || cmd == "PING" || cmd == "PONG" || cmd == "CAP";
}

std::string toUpper(const std::string& str) {
    std::string out(str);
    for (std::size_t i = 0; i < out.size(); i++) {
        unsigned char c = static_cast<unsigned char>(out[i]);
        if (c >= 'a' && c <= 'z')
            out[i] = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

} // namespace

Server::Server(void)
    : port_(0)
    , pass_("")
    , name_("ft_irc")
    , fd_(-1)
    , addr_()
    , status_(UNBOUND) {
}

Server::Server(int port, const std::string& pass)
    : port_(port)
    , pass_(pass)
    , name_("ft_irc")
    , fd_(-1)
    , addr_()
    , status_(UNBOUND) {
}

Server::~Server(void) {
    for (std::map<int, Client*>::iterator it = clients_.begin(); it != clients_.end(); ++it) {
        ::close(it->first);
        delete it->second;
    }
    clients_.clear();
    if (fd_ != -1) {
        ::close(fd_);
        fd_ = -1;
    }
}

void Server::init(void) {
    if (status_ != UNBOUND)
        throw std::runtime_error("Server: already initialized.");

    registerHandlers();
    socket();
    bind();
    listen();
}

void Server::socket(void) {
    // Creates a TCP socket with IPv4 as our domain (SOCK_STREAM -> TCP)
    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ == -1)
        throw std::runtime_error("Server: socket: " + std::string(std::strerror(errno)));

    // Set socket configuration to forcibly bind to a port that is still tied up
    // in temporary `TIME_WAIT` state by an old connection
    int yes = 1;
    if (::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) == -1)
        throw std::runtime_error("Server: socket: " + std::string(std::strerror(errno)));

    // Non-blocking, single fcntl call
    if (::fcntl(fd_, F_SETFL, O_NONBLOCK) == -1)
        throw std::runtime_error("Server: socket(fcntl): " + std::string(std::strerror(errno)));
}

void Server::bind(void) {
    std::memset(&addr_, 0, sizeof(addr_));

    addr_.sin_family = AF_INET;         // Address family (AF_INET -> IPv4)
    addr_.sin_port = htons(port_);      // Host -> network byte order
    addr_.sin_addr.s_addr = INADDR_ANY; // Bind to all local IPv4 interfaces

    if (::bind(fd_, (struct sockaddr *)&addr_, sizeof(addr_)) == -1)
        throw std::runtime_error("Server: bind: " + std::string(std::strerror(errno)));

    status_ = BOUND;
}

void Server::listen(void) {
    // SOMAXCONN defines the maximum length of the kernel's listen queue
    if (::listen(fd_, SOMAXCONN) == -1)
        throw std::runtime_error("Server: listen: " + std::string(std::strerror(errno)));

    status_ = LISTENING;

    std::cout << "\nServer is running on port " << port_ << std::endl;
    std::cout << "Listening for connections..." << std::endl;
}

void Server::registerHandlers(void) {
    handlers_["PASS"] = &Server::cmdPass;
    handlers_["NICK"] = &Server::cmdNick;
    handlers_["USER"] = &Server::cmdUser;
    handlers_["QUIT"] = &Server::cmdQuit;
    handlers_["PING"] = &Server::cmdPing;
    handlers_["PONG"] = &Server::cmdPong;
    handlers_["CAP"] = &Server::cmdCap;
    handlers_["MODE"] = &Server::cmdMode;
    handlers_["MOTD"] = &Server::cmdMotd;
    handlers_["LUSERS"] = &Server::cmdLusers;
    handlers_["VERSION"] = &Server::cmdVersion;
    handlers_["WHO"] = &Server::cmdWho;
    handlers_["WHOIS"] = &Server::cmdWhois;
}

Client* Server::findClient(int fd) {
    std::map<int, Client*>::iterator it = clients_.find(fd);
    return it == clients_.end() ? NULL : it->second;
}

void Server::setPollEvents(int fd, short events, bool enable) {
    for (std::size_t i = 0; i < pfds_.size(); i++) {
        if (pfds_[i].fd != fd)
            continue ;
        if (enable)
            pfds_[i].events = static_cast<short>(pfds_[i].events | events);
        else
            pfds_[i].events = static_cast<short>(pfds_[i].events & ~events);
        return ;
    }
}

/*
** Queue data for a client and ask poll() to report writability.
** The actual send() happens exclusively in handleClientWrite().
*/
void Server::queue(Client& cli, const std::string& data) {
    if (data.empty())
        return ;

    cli.appendOutBuffer(data);

    if (cli.getOutBuffer().size() > MAX_OUT_BUFFER) {
        cli.clearOutBuffer();
        cli.setClosing(true);
        setPollEvents(cli.getFildes(), POLLIN, false);
        setPollEvents(cli.getFildes(), POLLOUT, false);
        return ;
    }

    setPollEvents(cli.getFildes(), POLLOUT, true);
}

void Server::scheduleClose(Client& cli) {
    cli.setClosing(true);
    setPollEvents(cli.getFildes(), POLLIN, false);
    if (cli.getOutBuffer().empty())
        setPollEvents(cli.getFildes(), POLLOUT, false);
    else
        setPollEvents(cli.getFildes(), POLLOUT, true);
}

void Server::maybeWelcome(Client& cli) {
    if (!cli.isRegistered() || cli.isWelcomed())
        return ;

    cli.setWelcomed(true);

    std::string user = cli.getUserName().empty() ? "~" : cli.getUserName();

    numeric(cli, "001", ":Welcome to the ft_irc Network, " + cli.getNickName()
        + "!" + user + "@" + cli.getAddr());
    numeric(cli, "002", ":Your host is " + name_ + ", running version 1.0");
    numeric(cli, "003", ":This server was created for ft_irc");
    numeric(cli, "004", name_ + " 1.0 i itklo");
}

std::string Server::target(const Client& cli) const {
    return cli.getNickName().empty() ? "*" : cli.getNickName();
}

void Server::numeric(Client& cli, const std::string& code, const std::string& text) {
    queue(cli, ":" + name_ + " " + code + " " + target(cli) + " " + text + "\r\n");
}

void Server::handleClientConn(void) {
    struct sockaddr_in addr;
    socklen_t addrLen = sizeof(addr);

    // One accept per POLLIN event; poll() is level-triggered, so a pending
    // backlog will be reported again on the next iteration.
    int fd = ::accept(fd_, (struct sockaddr *)&addr, &addrLen);
    if (fd == -1)
        return ;

    // Accepted sockets must be non-blocking too. Single fcntl call.
    if (::fcntl(fd, F_SETFL, O_NONBLOCK) == -1) {
        ::close(fd);
        return ;
    }

    char strAddr[INET_ADDRSTRLEN];
    const char* converted = ::inet_ntop(AF_INET, &addr.sin_addr, strAddr, sizeof(strAddr));
    std::string peer = converted ? std::string(strAddr) : std::string("*");

    Client* cli = NULL;
    try {
        cli = new Client(fd, peer);
    } catch (...) {
        ::close(fd);
        return ;
    }

    clients_[fd] = cli;

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    pfds_.push_back(pfd);

    std::cout << "New client connected with fd: " << fd << std::endl;
}

/*
** Exactly one recv() per POLLIN event.
**
** The subject forbids relying on errno after read/recv or write/send, so
** there is no EAGAIN loop here: poll() is level-triggered and will report
** the fd again if bytes remain in the kernel.
*/
void Server::handleClientRead(int fd, std::set<int>& toRemove) {
    Client* cli = findClient(fd);
    if (!cli) {
        toRemove.insert(fd);
        return ;
    }
    if (cli->isClosing())
        return ;

    char buff[4096];
    ssize_t bytes = ::recv(fd, buff, sizeof(buff), 0);
    if (bytes < 0) {
        toRemove.insert(fd);
        return ;
    }

    // Clean EOF: let any already-queued reply drain before closing.
    if (bytes == 0) {
        if (cli->getOutBuffer().empty())
            toRemove.insert(fd);
        else
            scheduleClose(*cli);
        return ;
    }

    cli->appendInBuffer(std::string(buff, static_cast<std::size_t>(bytes)));
    processMessages(*cli);
}

/*
** Exactly one send() per POLLOUT event. A partial send simply leaves the
** remainder queued; poll() reports POLLOUT again on the next iteration.
*/
void Server::handleClientWrite(int fd, std::set<int>& toRemove) {
    Client* cli = findClient(fd);
    if (!cli) {
        toRemove.insert(fd);
        return ;
    }

    std::string& out = cli->getOutBuffer();
    if (out.empty()) {
        setPollEvents(fd, POLLOUT, false);
        if (cli->isClosing())
            toRemove.insert(fd);
        return ;
    }

    ssize_t sent = ::send(fd, out.c_str(), out.size(), MSG_NOSIGNAL);
    if (sent <= 0) {
        toRemove.insert(fd);
        return ;
    }

    out.erase(0, static_cast<std::size_t>(sent));

    if (out.empty()) {
        setPollEvents(fd, POLLOUT, false);
        if (cli->isClosing())
            toRemove.insert(fd);
    }
}

void Server::removeClient(int fd) {
    if (fd == fd_)
        return ;

    bool tracked = false;
    std::map<int, Client*>::iterator it = clients_.find(fd);
    if (it != clients_.end()) {
        releaseNick(*it->second);
        delete it->second;
        clients_.erase(it);
        tracked = true;
    }

    bool inPfds = false;
    for (std::vector<struct pollfd>::iterator pit = pfds_.begin(); pit != pfds_.end(); ++pit) {
        if (pit->fd == fd) {
            pfds_.erase(pit);
            inPfds = true;
            break ;
        }
    }

    if (tracked || inPfds)
        ::close(fd);
}

void Server::processMessages(Client& cli) {
    std::string& in = cli.getInBuffer();

    // IRC messages are CRLF-delimited; bare LF is tolerated for nc-style
    // clients. RFC 2812 output is always CRLF.
    while (!cli.isClosing()) {
        std::size_t nl = in.find('\n');
        if (nl == std::string::npos)
            break ;

        std::string line = in.substr(0, nl);
        in.erase(0, nl + 1);

        if (!line.empty() && line[line.size() - 1] == '\r')
            line.erase(line.size() - 1);

        // Empty lines are ignored (RFC 2812, section 2.3.1)
        if (line.empty())
            continue ;

        if (line.size() > MAX_LINE) {
            numeric(cli, "417", ":Input line was too long");
            continue ;
        }

        Message msg;
        if (parseMessage(line, msg))
            handleCommand(cli, msg);
    }

    if (!cli.isClosing() && in.size() > MAX_IN_BUFFER) {
        queue(cli, "ERROR :Input buffer overflow\r\n");
        scheduleClose(cli);
        in.clear();
    }
}

void Server::handleCommand(Client& cli, const Message& msg) {
    if (cli.isClosing())
        return ;

    std::map<std::string, Handler>::iterator it = handlers_.find(msg.command);
    if (it == handlers_.end()) {
        numeric(cli, "421", msg.command + " :Unknown command");
        return ;
    }

    if (!cli.isRegistered() && !isPreRegistrationCommand(msg.command)) {
        numeric(cli, "451", ":You have not registered");
        return ;
    }

    (this->*(it->second))(cli, msg);
}

void Server::releaseNick(Client& cli) {
    if (cli.getNickName().empty())
        return ;

    std::map<std::string, Client*>::iterator it = nicks_.find(toIrcLower(cli.getNickName()));
    if (it != nicks_.end() && it->second == &cli)
        nicks_.erase(it);
}

void Server::claimNick(Client& cli, const std::string& nick) {
    releaseNick(cli);
    cli.setNickName(nick);
    nicks_[toIrcLower(nick)] = &cli;
}

void Server::cmdPass(Client& cli, const Message& msg) {
    if (cli.hasPass() || cli.isRegistered()) {
        numeric(cli, "462", ":You may not reregister");
        return ;
    }

    if (msg.params.empty()) {
        numeric(cli, "461", "PASS :Not enough parameters");
        return ;
    }

    if (msg.params[0] != pass_) {
        numeric(cli, "464", ":Password incorrect");
        scheduleClose(cli);
        return ;
    }

    cli.setPassFlag();
    maybeWelcome(cli);
}

void Server::cmdNick(Client& cli, const Message& msg) {
    if (msg.params.empty()) {
        numeric(cli, "431", ":No nickname given");
        return ;
    }

    const std::string& nick = msg.params[0];

    if (!isValidNick(nick)) {
        numeric(cli, "432", nick + " :Erroneous nickname");
        return ;
    }

    std::string key = toIrcLower(nick);
    std::map<std::string, Client*>::iterator it = nicks_.find(key);
    if (it != nicks_.end() && it->second != &cli) {
        numeric(cli, "433", nick + " :Nickname is already in use");
        return ;
    }

    std::string oldNick = cli.getNickName();
    std::string oldUser = cli.getUserName().empty() ? "~" : cli.getUserName();
    std::string oldPrefix = oldNick + "!" + oldUser + "@" + cli.getAddr();
    bool wasWelcomed = cli.isWelcomed();

    claimNick(cli, nick);
    cli.setNickFlag();

    if (wasWelcomed && !oldNick.empty() && toIrcLower(oldNick) != key)
        queue(cli, ":" + oldPrefix + " NICK :" + nick + "\r\n");

    maybeWelcome(cli);
}

void Server::cmdUser(Client& cli, const Message& msg) {
    if (cli.hasUser() || cli.isRegistered()) {
        numeric(cli, "462", ":You may not reregister");
        return ;
    }

    // USER <username> <mode> <unused> <realname>
    if (msg.params.size() < 4) {
        numeric(cli, "461", "USER :Not enough parameters");
        return ;
    }

    cli.setUserName(msg.params[0]);
    cli.setRealName(msg.params[3]);
    cli.setUserFlag();
    maybeWelcome(cli);
}

void Server::cmdQuit(Client& cli, const Message& msg) {
    std::string reason = msg.params.empty() ? "Client quit" : msg.params[0];
    std::string nick = cli.getNickName().empty() ? "*" : cli.getNickName();

    queue(cli, "ERROR :Closing Link: " + nick + " (" + cli.getAddr()
        + ") [Quit: " + reason + "]\r\n");
    scheduleClose(cli);
}

void Server::cmdPing(Client& cli, const Message& msg) {
    if (msg.params.empty()) {
        numeric(cli, "409", ":No origin specified");
        return ;
    }
    queue(cli, ":" + name_ + " PONG " + name_ + " :" + msg.params[0] + "\r\n");
}

void Server::cmdPong(Client&, const Message&) {
}

// Minimal IRCv3 CAP negotiation so modern reference clients do not stall.
void Server::cmdCap(Client& cli, const Message& msg) {
    std::string sub = msg.params.empty() ? "" : toUpper(msg.params[0]);

    if (sub == "LS")
        queue(cli, ":" + name_ + " CAP * LS :\r\n");
    else if (sub == "LIST")
        queue(cli, ":" + name_ + " CAP * LIST :\r\n");
    else if (sub == "REQ")
        queue(cli, ":" + name_ + " CAP * NAK :"
            + (msg.params.size() > 1 ? msg.params[1] : "") + "\r\n");
    // CAP END, and anything else, is silently accepted.
}

void Server::cmdMode(Client& cli, const Message& msg) {
    if (msg.params.empty()) {
        numeric(cli, "461", "MODE :Not enough parameters");
        return ;
    }

    const std::string& t = msg.params[0];
    if (!t.empty() && (t[0] == '#' || t[0] == '&' || t[0] == '+' || t[0] == '!')) {
        numeric(cli, "403", t + " :No such channel");
        return ;
    }

    // User mode query/set is a no-op for now.
    numeric(cli, "221", "+");
}

void Server::cmdMotd(Client& cli, const Message&) {
    numeric(cli, "375", ":- " + name_ + " Message of the Day -");
    numeric(cli, "372", ":- No message of the day.");
    numeric(cli, "376", ":End of /MOTD command.");
}

void Server::cmdLusers(Client& cli, const Message&) {
    std::ostringstream count;
    count << clients_.size();

    numeric(cli, "251", ":There are " + count.str() + " users and 0 invisible on 1 servers");
    numeric(cli, "255", ":I have " + count.str() + " clients and 1 servers");
}

void Server::cmdVersion(Client& cli, const Message&) {
    numeric(cli, "351", "ft_irc-1.0. " + name_ + " :C++98 IRC server");
}

void Server::cmdWho(Client& cli, const Message& msg) {
    std::string mask = msg.params.empty() ? "*" : msg.params[0];
    numeric(cli, "315", mask + " :End of /WHO list.");
}

void Server::cmdWhois(Client& cli, const Message& msg) {
    if (msg.params.empty()) {
        numeric(cli, "461", "WHOIS :Not enough parameters");
        return ;
    }

    std::map<std::string, Client*>::iterator it = nicks_.find(toIrcLower(msg.params[0]));
    if (it == nicks_.end()) {
        numeric(cli, "401", msg.params[0] + " :No such nick/channel");
        return ;
    }

    Client& other = *it->second;
    numeric(cli, "311", msg.params[0] + " " + other.getUserName() + " "
        + other.getAddr() + " * :" + other.getRealName());
    numeric(cli, "312", msg.params[0] + " " + name_ + " :ft_irc");
    numeric(cli, "318", msg.params[0] + " :End of /WHOIS list.");
}

void Server::start(void) {
    if (status_ != LISTENING)
        throw std::runtime_error("Server: not initialized.");

    struct pollfd pfd;
    pfd.fd = fd_;
    pfd.events = POLLIN;
    pfd.revents = 0;
    pfds_.push_back(pfd);

    while (true) {
        // poll() timeout = -1 blocks until an event occurs
        int ready = ::poll(&pfds_[0], static_cast<nfds_t>(pfds_.size()), -1);
        if (ready < 0)
            continue ;

        std::set<int> toRemove;

        try {
            for (std::size_t i = 0; i < pfds_.size(); i++) {
                int fd = pfds_[i].fd;
                short revents = pfds_[i].revents;

                if (revents == 0 || toRemove.count(fd) != 0)
                    continue ;

                if (fd == fd_) {
                    if (revents & POLLIN)
                        handleClientConn();
                    continue ;
                }

                if (revents & (POLLERR | POLLNVAL)) {
                    toRemove.insert(fd);
                    continue ;
                }

                // Drain readable data before acting on a hangup.
                if (revents & POLLIN)
                    handleClientRead(fd, toRemove);

                if (toRemove.count(fd) == 0 && (revents & POLLOUT))
                    handleClientWrite(fd, toRemove);

                if (toRemove.count(fd) == 0 && (revents & POLLHUP)) {
                    Client* cli = findClient(fd);
                    if (cli && !cli->getOutBuffer().empty())
                        scheduleClose(*cli);
                    else
                        toRemove.insert(fd);
                }
            }

            // Clients that asked to close and have nothing left to send.
            for (std::map<int, Client*>::iterator it = clients_.begin(); it != clients_.end(); ++it) {
                if (it->second->isClosing() && it->second->getOutBuffer().empty())
                    toRemove.insert(it->first);
            }
        } catch (const std::exception& e) {
            // Keep the server alive even if one client triggers an allocation
            // failure or another recoverable error.
            std::cerr << "Server: event loop: " << e.what() << std::endl;
        } catch (...) {
            std::cerr << "Server: event loop: unknown error" << std::endl;
        }

        for (std::set<int>::iterator it = toRemove.begin(); it != toRemove.end(); ++it)
            removeClient(*it);
    }
}
