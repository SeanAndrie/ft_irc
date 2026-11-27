#include "../includes/Server.hpp"

#include <cerrno>
#include <cctype>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <unistd.h>
#include <sstream>
#include <iostream>
#include <limits>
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

std::vector<std::string> splitComma(const std::string& value) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= value.size()) {
        std::size_t comma = value.find(',', start);
        if (comma == std::string::npos)
            comma = value.size();
        parts.push_back(value.substr(start, comma - start));
        if (comma == value.size())
            break ;
        start = comma + 1;
    }
    return parts;
}

std::string formatCreatedAt(void) {
    std::time_t now = std::time(NULL);
    std::tm* utc = std::gmtime(&now);
    char buffer[64];
    if (utc == NULL || std::strftime(buffer, sizeof(buffer), "%a %b %d %Y %H:%M:%S UTC", utc) == 0)
        return "Thu Jan 01 1970 00:00:00 UTC";
    return std::string(buffer);
}

std::string capLine(const std::string& line) {
    std::string body(line);
    if (!body.empty() && body[body.size() - 1] == '\n')
        body.erase(body.size() - 1);
    if (!body.empty() && body[body.size() - 1] == '\r')
        body.erase(body.size() - 1);
    if (body.size() > MAX_LINE)
        body.erase(MAX_LINE);
    return body + "\r\n";
}

bool parsePositiveSize(const std::string& value, std::size_t& result) {
    if (value.empty())
        return false;
    std::size_t parsed = 0;
    for (std::size_t i = 0; i < value.size(); i++) {
        unsigned char c = static_cast<unsigned char>(value[i]);
        if (!std::isdigit(c))
            return false;
        std::size_t digit = static_cast<std::size_t>(c - '0');
        if (parsed > (std::numeric_limits<std::size_t>::max() - digit) / 10)
            return false;
        parsed = parsed * 10 + digit;
    }
    if (parsed == 0)
        return false;
    result = parsed;
    return true;
}

bool hasInvisibleUserMode(const std::string& value) {
    if (value.find("+i") != std::string::npos)
        return true;

    unsigned int mask = 0;
    for (std::size_t i = 0; i < value.size(); i++) {
        unsigned char c = static_cast<unsigned char>(value[i]);
        if (!std::isdigit(c))
            return false;
        unsigned int digit = static_cast<unsigned int>(c - '0');
        if (mask > (std::numeric_limits<unsigned int>::max() - digit) / 10)
            return false;
        mask = mask * 10 + digit;
    }
    return (mask & 8) != 0;
}

} // namespace

Server::Server(void)
    : port_(0)
    , pass_("")
    , name_("ftirc.local")
    , createdAt_(formatCreatedAt())
    , fd_(-1)
    , addr_()
    , status_(UNBOUND) {
}

Server::Server(int port, const std::string& pass)
    : port_(port)
    , pass_(pass)
    , name_("ftirc.local")
    , createdAt_(formatCreatedAt())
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
    for (std::map<std::string, Channel*>::iterator it = channels_.begin(); it != channels_.end(); ++it)
        delete it->second;
    channels_.clear();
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
    handlers_["JOIN"] = &Server::cmdJoin;
    handlers_["PART"] = &Server::cmdPart;
    handlers_["PRIVMSG"] = &Server::cmdPrivmsg;
    handlers_["NOTICE"] = &Server::cmdNotice;
    handlers_["KICK"] = &Server::cmdKick;
    handlers_["INVITE"] = &Server::cmdInvite;
    handlers_["TOPIC"] = &Server::cmdTopic;
    handlers_["NAMES"] = &Server::cmdNames;
    handlers_["LIST"] = &Server::cmdList;
}

Client* Server::findClient(int fd) {
    std::map<int, Client*>::iterator it = clients_.find(fd);
    return it == clients_.end() ? NULL : it->second;
}

Channel* Server::findChannel(const std::string& name) {
    std::map<std::string, Channel*>::iterator it = channels_.find(toIrcLower(name));
    return it == channels_.end() ? NULL : it->second;
}

bool Server::isValidChannelName(const std::string& name) const {
    if (name.size() < 2 || name.size() > 50 || (name[0] != '#' && name[0] != '&'))
        return false;
    for (std::size_t i = 1; i < name.size(); i++) {
        unsigned char c = static_cast<unsigned char>(name[i]);
        if (c <= 32 || c == 127 || c == ',' || c == ':')
            return false;
    }
    return true;
}

void Server::broadcast(Channel& channel, const std::string& line, const Client* except) {
    const std::map<int, Client*>& members = channel.getMembers();
    for (std::map<int, Client*>::const_iterator it = members.begin(); it != members.end(); ++it) {
        if (it->second != except && !it->second->isClosing())
            queue(*it->second, line);
    }
}

void Server::sendNames(Channel& channel, Client& cli) {
    const std::map<int, Client*>& members = channel.getMembers();
    std::string line = ":" + name_ + " 353 " + target(cli) + " = "
        + channel.getName() + " :";
    for (std::map<int, Client*>::const_iterator it = members.begin(); it != members.end(); ++it) {
        std::string nick = (channel.isOperator(it->first) ? "@" : "")
            + it->second->getNickName();
        std::size_t extra = nick.size() + (line[line.size() - 1] == ':' ? 0 : 1);
        if (line.size() + extra > MAX_LINE) {
            queue(cli, line + "\r\n");
            line = ":" + name_ + " 353 " + target(cli) + " = "
                + channel.getName() + " :";
        }
        if (line[line.size() - 1] != ':')
            line += " ";
        line += nick;
    }
    queue(cli, line + "\r\n");
}

void Server::removeFromChannel(const std::string& key, Client& cli) {
    std::map<std::string, Channel*>::iterator it = channels_.find(key);
    if (it == channels_.end())
        return ;
    Channel* channel = it->second;
    if (!channel->removeMember(cli.getFildes()))
        return ;
    if (channel->isEmpty()) {
        delete channel;
        channels_.erase(it);
        return ;
    }
    channel->promoteFirstMember();
}

void Server::removeFromAllChannels(Client& cli, const std::string& reason, bool announce) {
    for (std::map<std::string, Channel*>::iterator it = channels_.begin(); it != channels_.end();) {
        Channel* channel = it->second;
        channel->removeInvitation(cli.getFildes());
        if (channel->hasMember(cli.getFildes())) {
            if (announce)
                broadcast(*channel, ":" + cli.getPrefix() + " QUIT :" + reason + "\r\n", &cli);
            channel->removeMember(cli.getFildes());
            if (channel->isEmpty()) {
                delete channel;
                std::map<std::string, Channel*>::iterator doomed = it;
                ++it;
                channels_.erase(doomed);
                continue ;
            }
            channel->promoteFirstMember();
        }
        ++it;
    }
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

    std::string capped;
    std::size_t start = 0;
    while (start < data.size()) {
        std::size_t newline = data.find('\n', start);
        if (newline == std::string::npos) {
            capped += capLine(data.substr(start));
            break ;
        }
        capped += capLine(data.substr(start, newline - start + 1));
        start = newline + 1;
    }

    cli.appendOutBuffer(capped);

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

    numeric(cli, "001", ":Welcome to the Internet Relay Network "
        + cli.getNickName() + "!" + user + "@" + cli.getAddr());
    numeric(cli, "002", ":Your host is " + name_ + ", running version 1.0");
    numeric(cli, "003", ":This server was created " + createdAt_);
    numeric(cli, "004", name_ + " 1.0 i iklot");
    numeric(cli, "005", "CHANTYPES=#& PREFIX=(o)@ CHANMODES=,k,l,imt "
        "CASEMAPPING=rfc1459 NETWORK=ftirc :are supported by this server");
}

std::string Server::target(const Client& cli) const {
    return cli.getNickName().empty() ? "*" : cli.getNickName();
}

void Server::numeric(Client& cli, const std::string& code, const std::string& text) {
    queue(cli, ":" + name_ + " " + code + " " + target(cli) + " " + text + "\r\n");
}

std::string Server::userModes(const Client& cli) const {
    return cli.isInvisible() ? "+i" : "+";
}

bool Server::matchesMask(const std::string& mask, const std::string& value) const {
    std::string pattern = toIrcLower(mask);
    std::string text = toIrcLower(value);
    std::size_t p = 0;
    std::size_t v = 0;
    std::size_t star = std::string::npos;
    std::size_t retry = 0;

    while (v < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[v])) {
            p++;
            v++;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            retry = v;
        } else if (star != std::string::npos) {
            p = star + 1;
            v = ++retry;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*')
        p++;
    return p == pattern.size();
}

bool Server::sharesChannel(const Client& one, const Client& other) const {
    for (std::map<std::string, Channel*>::const_iterator it = channels_.begin();
        it != channels_.end(); ++it) {
        if (it->second->hasMember(one.getFildes())
            && it->second->hasMember(other.getFildes()))
            return true;
    }
    return false;
}

void Server::sendWhoEntry(Client& cli, Client& other, const std::string& channel) {
    std::string user = other.getUserName().empty() ? "~" : other.getUserName();
    std::string flags = "H";
    Channel* ch = findChannel(channel);
    if (ch && ch->hasMember(other.getFildes()) && ch->isOperator(other.getFildes()))
        flags += "@";
    numeric(cli, "352", channel + " " + user + " " + other.getAddr() + " "
        + name_ + " " + other.getNickName() + " " + flags + " :0 "
        + other.getRealName());
}

void Server::sendWhoisChannels(Client& cli, Client& other) {
    std::string list;
    for (std::map<std::string, Channel*>::const_iterator it = channels_.begin();
        it != channels_.end(); ++it) {
        Channel* channel = it->second;
        if (!channel->hasMember(other.getFildes()))
            continue ;
        if (!list.empty())
            list += " ";
        if (channel->isOperator(other.getFildes()))
            list += "@";
        list += channel->getName();
    }
    if (!list.empty())
        numeric(cli, "319", other.getNickName() + " :" + list);
}

void Server::sendTopic(Client& cli, const Channel& channel) {
    if (channel.getTopic().empty()) {
        numeric(cli, "331", channel.getName() + " :No topic is set");
        return ;
    }
    numeric(cli, "332", channel.getName() + " :" + channel.getTopic());
    std::ostringstream when;
    when << channel.getTopicTime();
    numeric(cli, "333", channel.getName() + " " + channel.getTopicSetter()
        + " " + when.str());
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
        removeFromAllChannels(*it->second, "Connection closed", !it->second->isClosing());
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

    if (!cli.isRegistered() && !isPreRegistrationCommand(msg.command)) {
        numeric(cli, "451", ":You have not registered");
        return ;
    }

    std::map<std::string, Handler>::iterator it = handlers_.find(msg.command);
    if (it == handlers_.end()) {
        numeric(cli, "421", msg.command + " :Unknown command");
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
        numeric(cli, "462", ":Unauthorized command (already registered)");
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

    if (wasWelcomed && !oldNick.empty() && oldNick != nick) {
        std::string line = ":" + oldPrefix + " NICK " + nick + "\r\n";
        std::set<int> notified;
        for (std::map<std::string, Channel*>::iterator channelIt = channels_.begin();
            channelIt != channels_.end(); ++channelIt) {
            Channel* channel = channelIt->second;
            if (!channel->hasMember(cli.getFildes()))
                continue ;
            const std::map<int, Client*>& members = channel->getMembers();
            for (std::map<int, Client*>::const_iterator memberIt = members.begin();
                memberIt != members.end(); ++memberIt) {
                if (notified.insert(memberIt->first).second)
                    queue(*memberIt->second, line);
            }
        }
        if (notified.find(cli.getFildes()) == notified.end())
            queue(cli, line);
    }

    maybeWelcome(cli);
}

void Server::cmdUser(Client& cli, const Message& msg) {
    if (cli.hasUser() || cli.isRegistered()) {
        numeric(cli, "462", ":Unauthorized command (already registered)");
        return ;
    }

    // USER <username> <mode> <unused> <realname>
    if (msg.params.size() < 4) {
        numeric(cli, "461", "USER :Not enough parameters");
        return ;
    }

    cli.setUserName(msg.params[0]);
    cli.setRealName(msg.params[3]);

    // RFC 2812 section 3.1.3: the numeric mode field is a bitmask and bit 8
    // requests invisible mode. Accept "+i" as a lenient alternative.
    cli.setInvisible(hasInvisibleUserMode(msg.params[1]));

    cli.setUserFlag();
    maybeWelcome(cli);
}

void Server::cmdQuit(Client& cli, const Message& msg) {
    std::string reason = msg.params.empty() ? "Client quit" : msg.params[0];
    std::string nick = cli.getNickName().empty() ? "*" : cli.getNickName();

    removeFromAllChannels(cli, reason, true);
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
    if (!t.empty() && (t[0] == '#' || t[0] == '&')) {
        Channel* channel = findChannel(t);
        if (!channel) {
            numeric(cli, "403", t + " :No such channel");
            return ;
        }
        if (msg.params.size() < 2) {
            std::string modes = "+";
            std::string args;
            if (channel->isInviteOnly())
                modes += "i";
            if (channel->isTopicRestricted())
                modes += "t";
            if (!channel->getKey().empty()) {
                modes += "k";
                if (channel->hasMember(cli.getFildes()))
                    args += " " + channel->getKey();
                else
                    args += " *";
            }
            if (channel->hasLimit()) {
                std::ostringstream limit;
                limit << channel->getUserLimit();
                modes += "l";
                args += " " + limit.str();
            }
            numeric(cli, "324", channel->getName() + " " + modes + args);
            return ;
        }
        // irssi queries the ban list after joining. We do not implement bans,
        // so report an empty list instead of an unknown-mode error.
        if (msg.params.size() == 2 && msg.params[1] == "b") {
            numeric(cli, "368", channel->getName() + " :End of channel ban list");
            return ;
        }
        if (!channel->hasMember(cli.getFildes())) {
            numeric(cli, "442", channel->getName() + " :You're not on that channel");
            return ;
        }
        if (!channel->isOperator(cli.getFildes())) {
            numeric(cli, "482", channel->getName() + " :You're not channel operator");
            return ;
        }

        const std::string& modeString = msg.params[1];
        bool adding = true;
        bool haveSign = false;
        std::size_t argIndex = 2;
        std::string changed;
        std::string modeArgs;
        bool promotedByLastOp = false;
        char lastSign = '\0';
        for (std::size_t i = 0; i < modeString.size(); i++) {
            char mode = modeString[i];
            if (mode == '+' || mode == '-') {
                adding = mode == '+';
                haveSign = true;
                continue ;
            }
            if (!haveSign) {
                numeric(cli, "472", std::string(1, mode) + " :is unknown mode char to me for " + channel->getName());
                continue ;
            }

            if (mode == 'i' || mode == 't') {
                bool oldState = mode == 'i' ? channel->isInviteOnly() : channel->isTopicRestricted();
                if (oldState == adding)
                    continue ;
                if (mode == 'i')
                    channel->setInviteOnly(adding);
                else
                    channel->setTopicRestricted(adding);
            } else if (mode == 'k') {
                if (adding) {
                    if (argIndex >= msg.params.size()) {
                        numeric(cli, "461", "MODE :Not enough parameters");
                        continue ;
                    }
                    std::string key = msg.params[argIndex++];
                    if (key.empty() || key.size() > 23
                        || key.find_first_of(" \r\n") != std::string::npos) {
                        numeric(cli, "696", channel->getName() + " k " + key + " :Invalid mode parameter");
                        continue ;
                    }
                    if (channel->getKey() == key)
                        continue ;
                    channel->setKey(key);
                    if (!modeArgs.empty())
                        modeArgs += " ";
                    modeArgs += key;
                } else {
                    if (channel->getKey().empty())
                        continue ;
                    channel->setKey("");
                }
            } else if (mode == 'l') {
                if (adding) {
                    if (argIndex >= msg.params.size()) {
                        numeric(cli, "461", "MODE :Not enough parameters");
                        continue ;
                    }
                    std::size_t limit = 0;
                    const std::string& value = msg.params[argIndex++];
                    if (!parsePositiveSize(value, limit)) {
                        numeric(cli, "696", channel->getName() + " l " + value + " :Invalid mode parameter");
                        continue ;
                    }
                    if (channel->hasLimit() && channel->getUserLimit() == limit)
                        continue ;
                    channel->setUserLimit(limit);
                    if (!modeArgs.empty())
                        modeArgs += " ";
                    std::ostringstream limitText;
                    limitText << limit;
                    modeArgs += limitText.str();
                } else {
                    if (!channel->hasLimit())
                        continue ;
                    channel->clearUserLimit();
                }
            } else if (mode == 'o') {
                if (argIndex >= msg.params.size()) {
                    numeric(cli, "461", "MODE :Not enough parameters");
                    continue ;
                }
                const std::string& nick = msg.params[argIndex++];
                std::map<std::string, Client*>::iterator targetIt = nicks_.find(toIrcLower(nick));
                if (targetIt == nicks_.end()) {
                    numeric(cli, "401", nick + " :No such nick/channel");
                    continue ;
                }
                Client* targetClient = targetIt->second;
                if (!channel->hasMember(targetClient->getFildes())) {
                    numeric(cli, "441", nick + " " + channel->getName()
                        + " :They aren't on that channel");
                    continue ;
                }
                if (channel->isOperator(targetClient->getFildes()) == adding)
                    continue ;
                // A sole operator must not deop themselves: that would leave
                // a populated channel with no one able to manage it.
                if (!adding) {
                    bool hasOtherMember = false;
                    const std::map<int, Client*>& members = channel->getMembers();
                    for (std::map<int, Client*>::const_iterator memberIt = members.begin();
                        memberIt != members.end(); ++memberIt) {
                        if (memberIt->first != targetClient->getFildes()) {
                            hasOtherMember = true;
                            break ;
                        }
                    }
                    if (!hasOtherMember)
                        continue ;
                }
                channel->setOperator(targetClient->getFildes(), adding);
                if (!modeArgs.empty())
                    modeArgs += " ";
                modeArgs += targetClient->getNickName();

                // Never leave a populated channel without an operator when
                // the last one is removed with MODE -o.
                if (!adding && !channel->hasOperators() && !channel->isEmpty()) {
                    const std::map<int, Client*>& members = channel->getMembers();
                    int promotedFd = -1;
                    Client* promoted = NULL;
                    for (std::map<int, Client*>::const_iterator memberIt = members.begin();
                        memberIt != members.end(); ++memberIt) {
                        if (memberIt->first == targetClient->getFildes())
                            continue ;
                        promotedFd = memberIt->first;
                        promoted = memberIt->second;
                        break ;
                    }
                    if (promoted && promotedFd != -1) {
                        channel->setOperator(promotedFd, true);
                        promotedByLastOp = true;
                        modeArgs += " " + promoted->getNickName();
                    }
                }
            } else {
                numeric(cli, "472", std::string(1, mode)
                    + " :is unknown mode char to me for " + channel->getName());
                continue ;
            }

            if (lastSign != (adding ? '+' : '-')) {
                changed += adding ? "+" : "-";
                lastSign = adding ? '+' : '-';
            }
            changed += mode;
        }
        if (promotedByLastOp)
            changed += "+o";

        if (!changed.empty()) {
            std::string line = ":" + cli.getPrefix() + " MODE " + channel->getName()
                + " " + changed;
            if (!modeArgs.empty())
                line += " " + modeArgs;
            line += "\r\n";
            broadcast(*channel, line, NULL);
        }
        return ;
    }

    if (toIrcLower(t) != toIrcLower(cli.getNickName())) {
        numeric(cli, "502", t + " :Cannot change mode for other users");
        return ;
    }

    if (msg.params.size() == 1) {
        numeric(cli, "221", userModes(cli));
        return ;
    }

    bool adding = true;
    bool haveSign = false;
    const std::string& modeString = msg.params[1];
    for (std::size_t i = 0; i < modeString.size(); i++) {
        char mode = modeString[i];
        if (mode == '+' || mode == '-') {
            adding = mode == '+';
            haveSign = true;
            continue ;
        }
        if (mode != 'i') {
            numeric(cli, "501", ":Unknown MODE flag");
            continue ;
        }
        if (!haveSign)
            adding = true;
        if (cli.isInvisible() != adding)
            cli.setInvisible(adding);
    }

    numeric(cli, "221", userModes(cli));
}

void Server::cmdMotd(Client& cli, const Message&) {
    numeric(cli, "375", ":- " + name_ + " Message of the day - ");
    numeric(cli, "372", ":- No message of the day.");
    numeric(cli, "376", ":End of MOTD command");
}

void Server::cmdLusers(Client& cli, const Message&) {
    std::size_t invisible = 0;
    for (std::map<int, Client*>::const_iterator it = clients_.begin();
        it != clients_.end(); ++it) {
        if (it->second->isInvisible())
            invisible++;
    }

    std::ostringstream visibleCount;
    visibleCount << clients_.size() - invisible;
    std::ostringstream invisibleCount;
    invisibleCount << invisible;
    std::ostringstream totalCount;
    totalCount << clients_.size();

    numeric(cli, "251", ":There are " + visibleCount.str() + " users and "
        + invisibleCount.str() + " invisible on 1 servers");
    numeric(cli, "255", ":I have " + totalCount.str() + " clients and 1 servers");
}

void Server::cmdVersion(Client& cli, const Message&) {
    numeric(cli, "351", "1.0.0 " + name_ + " :C++98 IRC server");
}

void Server::cmdWho(Client& cli, const Message& msg) {
    std::string mask = msg.params.empty() ? "*" : msg.params[0];
    bool isChannel = !mask.empty() && (mask[0] == '#' || mask[0] == '&');

    if (isChannel) {
        Channel* channel = findChannel(mask);
        if (channel) {
            const std::map<int, Client*>& members = channel->getMembers();
            for (std::map<int, Client*>::const_iterator it = members.begin();
                it != members.end(); ++it) {
                Client* other = it->second;
                if (other->isInvisible() && other != &cli
                    && !channel->hasMember(cli.getFildes()))
                    continue ;
                sendWhoEntry(cli, *other, channel->getName());
            }
        }
    } else {
        for (std::map<int, Client*>::const_iterator it = clients_.begin();
            it != clients_.end(); ++it) {
            Client* other = it->second;
            if (other->isInvisible() && other != &cli && !sharesChannel(cli, *other))
                continue ;
            if (matchesMask(mask, other->getNickName()))
                sendWhoEntry(cli, *other, "*");
        }
    }

    numeric(cli, "315", mask + " :End of /WHO list.");
}

void Server::cmdWhois(Client& cli, const Message& msg) {
    if (msg.params.empty()) {
        numeric(cli, "431", ":No nickname given");
        return ;
    }

    const std::string& nick = msg.params[msg.params.size() - 1];
    std::map<std::string, Client*>::iterator it = nicks_.find(toIrcLower(nick));
    if (it == nicks_.end()) {
        numeric(cli, "401", nick + " :No such nick/channel");
        return ;
    }

    Client& other = *it->second;
    std::string user = other.getUserName().empty() ? "~" : other.getUserName();
    numeric(cli, "311", other.getNickName() + " " + user + " "
        + other.getAddr() + " * :" + other.getRealName());
    numeric(cli, "312", other.getNickName() + " " + name_ + " :IRC server");
    sendWhoisChannels(cli, other);
    numeric(cli, "318", other.getNickName() + " :End of /WHOIS list.");
}

void Server::cmdJoin(Client& cli, const Message& msg) {
    if (msg.params.empty()) {
        numeric(cli, "461", "JOIN :Not enough parameters");
        return ;
    }

    if (msg.params[0] == "0") {
        std::vector<std::string> joined;
        for (std::map<std::string, Channel*>::const_iterator it = channels_.begin();
            it != channels_.end(); ++it) {
            if (it->second->hasMember(cli.getFildes()))
                joined.push_back(it->first);
        }
        for (std::size_t i = 0; i < joined.size(); i++) {
            Channel* channel = findChannel(joined[i]);
            if (!channel)
                continue ;
            broadcast(*channel, ":" + cli.getPrefix() + " PART " + channel->getName()
                + " :Leaving all channels\r\n", NULL);
            removeFromChannel(joined[i], cli);
        }
        return ;
    }

    std::vector<std::string> names = splitComma(msg.params[0]);
    std::vector<std::string> keys;
    if (msg.params.size() > 1)
        keys = splitComma(msg.params[1]);

    for (std::size_t i = 0; i < names.size(); i++) {
        const std::string& channelName = names[i];
        if (!isValidChannelName(channelName)) {
            numeric(cli, "476", channelName + " :Bad Channel Mask");
            continue ;
        }

        std::string key = toIrcLower(channelName);
        Channel* channel = findChannel(channelName);
        bool created = false;
        if (!channel) {
            channel = new Channel(channelName);
            channels_[key] = channel;
            created = true;
        }

        if (channel->hasMember(cli.getFildes()))
            continue ;

        std::string suppliedKey = i < keys.size() ? keys[i] : "";
        if (!channel->getKey().empty() && channel->getKey() != suppliedKey) {
            numeric(cli, "475", channel->getName() + " :Cannot join channel (+k)");
            if (created) {
                delete channel;
                channels_.erase(key);
            }
            continue ;
        }
        if (channel->isInviteOnly() && !channel->isInvited(cli.getFildes())) {
            numeric(cli, "473", channel->getName() + " :Cannot join channel (+i)");
            if (created) {
                delete channel;
                channels_.erase(key);
            }
            continue ;
        }
        if (channel->isFull()) {
            numeric(cli, "471", channel->getName() + " :Cannot join channel (+l)");
            if (created) {
                delete channel;
                channels_.erase(key);
            }
            continue ;
        }

        channel->addMember(cli, created);
        channel->removeInvitation(cli.getFildes());
        broadcast(*channel, ":" + cli.getPrefix() + " JOIN " + channel->getName() + "\r\n", NULL);
        sendTopic(cli, *channel);
        sendNames(*channel, cli);
        numeric(cli, "366", channel->getName() + " :End of /NAMES list.");
    }
}

void Server::cmdPart(Client& cli, const Message& msg) {
    if (msg.params.empty()) {
        numeric(cli, "461", "PART :Not enough parameters");
        return ;
    }

    std::vector<std::string> names = splitComma(msg.params[0]);
    std::string reason = msg.params.size() > 1 ? msg.params[1] : cli.getNickName();
    for (std::size_t i = 0; i < names.size(); i++) {
        Channel* channel = findChannel(names[i]);
        if (!channel) {
            numeric(cli, "403", names[i] + " :No such channel");
            continue ;
        }
        if (!channel->hasMember(cli.getFildes())) {
            numeric(cli, "442", channel->getName() + " :You're not on that channel");
            continue ;
        }
        broadcast(*channel, ":" + cli.getPrefix() + " PART " + channel->getName()
            + " :" + reason + "\r\n", NULL);
        removeFromChannel(toIrcLower(channel->getName()), cli);
    }
}

void Server::cmdPrivmsg(Client& cli, const Message& msg) {
    if (msg.params.empty() || msg.params[0].empty()) {
        numeric(cli, "411", ":No recipient given (PRIVMSG)");
        return ;
    }
    if (msg.params.size() < 2 || msg.params[1].empty()) {
        numeric(cli, "412", ":No text to send");
        return ;
    }

    std::vector<std::string> targets = splitComma(msg.params[0]);
    for (std::size_t i = 0; i < targets.size(); i++) {
        const std::string& recipient = targets[i];
        if (recipient.empty())
            continue ;
        if (recipient[0] == '#' || recipient[0] == '&') {
            Channel* channel = findChannel(recipient);
            if (!channel) {
                numeric(cli, "403", recipient + " :No such channel");
                continue ;
            }
            if (!channel->hasMember(cli.getFildes())) {
                numeric(cli, "404", channel->getName() + " :Cannot send to channel");
                continue ;
            }
            broadcast(*channel, ":" + cli.getPrefix() + " PRIVMSG "
                + channel->getName() + " :" + msg.params[1] + "\r\n", &cli);
            continue ;
        }

        std::map<std::string, Client*>::iterator it = nicks_.find(toIrcLower(recipient));
        if (it == nicks_.end()) {
            numeric(cli, "401", recipient + " :No such nick/channel");
            continue ;
        }
        queue(*it->second, ":" + cli.getPrefix() + " PRIVMSG "
            + it->second->getNickName() + " :" + msg.params[1] + "\r\n");
    }
}

void Server::cmdNotice(Client& cli, const Message& msg) {
    if (msg.params.size() < 2 || msg.params[0].empty() || msg.params[1].empty())
        return ;

    std::vector<std::string> targets = splitComma(msg.params[0]);
    for (std::size_t i = 0; i < targets.size(); i++) {
        const std::string& recipient = targets[i];
        if (recipient.empty())
            continue ;
        if (recipient[0] == '#' || recipient[0] == '&') {
            Channel* channel = findChannel(recipient);
            if (!channel || !channel->hasMember(cli.getFildes()))
                continue ;
            broadcast(*channel, ":" + cli.getPrefix() + " NOTICE "
                + channel->getName() + " :" + msg.params[1] + "\r\n", &cli);
            continue ;
        }
        std::map<std::string, Client*>::iterator it = nicks_.find(toIrcLower(recipient));
        if (it != nicks_.end())
            queue(*it->second, ":" + cli.getPrefix() + " NOTICE "
                + it->second->getNickName() + " :" + msg.params[1] + "\r\n");
    }
}

void Server::cmdKick(Client& cli, const Message& msg) {
    if (msg.params.size() < 2) {
        numeric(cli, "461", "KICK :Not enough parameters");
        return ;
    }
    Channel* channel = findChannel(msg.params[0]);
    if (!channel) {
        numeric(cli, "403", msg.params[0] + " :No such channel");
        return ;
    }
    if (!channel->hasMember(cli.getFildes())) {
        numeric(cli, "442", channel->getName() + " :You're not on that channel");
        return ;
    }
    if (!channel->isOperator(cli.getFildes())) {
        numeric(cli, "482", channel->getName() + " :You're not channel operator");
        return ;
    }

    std::map<std::string, Client*>::iterator targetIt = nicks_.find(toIrcLower(msg.params[1]));
    if (targetIt == nicks_.end()) {
        numeric(cli, "401", msg.params[1] + " :No such nick/channel");
        return ;
    }
    Client* kicked = targetIt->second;
    if (!channel->hasMember(kicked->getFildes())) {
        numeric(cli, "441", msg.params[1] + " " + channel->getName()
            + " :They aren't on that channel");
        return ;
    }

    std::string reason = msg.params.size() > 2 ? msg.params[2] : cli.getNickName();
    broadcast(*channel, ":" + cli.getPrefix() + " KICK " + channel->getName()
        + " " + kicked->getNickName() + " :" + reason + "\r\n", NULL);
    removeFromChannel(toIrcLower(channel->getName()), *kicked);
}

void Server::cmdInvite(Client& cli, const Message& msg) {
    if (msg.params.size() < 2) {
        numeric(cli, "461", "INVITE :Not enough parameters");
        return ;
    }
    std::map<std::string, Client*>::iterator targetIt = nicks_.find(toIrcLower(msg.params[0]));
    if (targetIt == nicks_.end()) {
        numeric(cli, "401", msg.params[0] + " :No such nick/channel");
        return ;
    }
    Channel* channel = findChannel(msg.params[1]);
    if (!channel) {
        numeric(cli, "403", msg.params[1] + " :No such channel");
        return ;
    }
    if (!channel->hasMember(cli.getFildes())) {
        numeric(cli, "442", channel->getName() + " :You're not on that channel");
        return ;
    }
    if (channel->hasMember(targetIt->second->getFildes())) {
        numeric(cli, "443", targetIt->second->getNickName() + " "
            + channel->getName() + " :is already on channel");
        return ;
    }
    if (channel->isInviteOnly() && !channel->isOperator(cli.getFildes())) {
        numeric(cli, "482", channel->getName() + " :You're not channel operator");
        return ;
    }

    channel->addInvitation(targetIt->second->getFildes());
    numeric(cli, "341", targetIt->second->getNickName() + " " + channel->getName());
    queue(*targetIt->second, ":" + cli.getPrefix() + " INVITE "
        + targetIt->second->getNickName() + " " + channel->getName() + "\r\n");
}

void Server::cmdTopic(Client& cli, const Message& msg) {
    if (msg.params.empty()) {
        numeric(cli, "461", "TOPIC :Not enough parameters");
        return ;
    }
    Channel* channel = findChannel(msg.params[0]);
    if (!channel) {
        numeric(cli, "403", msg.params[0] + " :No such channel");
        return ;
    }
    if (msg.params.size() == 1) {
        sendTopic(cli, *channel);
        return ;
    }
    if (!channel->hasMember(cli.getFildes())) {
        numeric(cli, "442", channel->getName() + " :You're not on that channel");
        return ;
    }
    if (channel->isTopicRestricted() && !channel->isOperator(cli.getFildes())) {
        numeric(cli, "482", channel->getName() + " :You're not channel operator");
        return ;
    }

    unsigned long topicTime = static_cast<unsigned long>(std::time(NULL));
    channel->setTopic(msg.params[1], cli.getPrefix(), topicTime);
    broadcast(*channel, ":" + cli.getPrefix() + " TOPIC " + channel->getName()
        + " :" + channel->getTopic() + "\r\n", NULL);
}

void Server::cmdNames(Client& cli, const Message& msg) {
    std::vector<std::string> names;
    if (msg.params.empty()) {
        for (std::map<std::string, Channel*>::iterator it = channels_.begin();
            it != channels_.end(); ++it)
            names.push_back(it->second->getName());
    } else {
        names = splitComma(msg.params[0]);
    }

    std::vector<Channel*> found;
    for (std::size_t i = 0; i < names.size(); i++) {
        Channel* channel = findChannel(names[i]);
        if (!channel)
            continue ;
        sendNames(*channel, cli);
        found.push_back(channel);
    }
    for (std::size_t i = 0; i < found.size(); i++) {
        numeric(cli, "366", found[i]->getName() + " :End of /NAMES list.");
    }
    if (found.empty())
        numeric(cli, "366", "* :End of /NAMES list.");
}

void Server::cmdList(Client& cli, const Message&) {
    numeric(cli, "321", ":Channel list");
    for (std::map<std::string, Channel*>::const_iterator it = channels_.begin();
        it != channels_.end(); ++it) {
        const Channel* channel = it->second;
        std::ostringstream count;
        count << channel->getMembers().size();
        numeric(cli, "322", channel->getName() + " " + count.str() + " :"
            + channel->getTopic());
    }
    numeric(cli, "323", ":End of LIST");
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
