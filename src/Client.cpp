#include "../includes/Client.hpp"
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <arpa/inet.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>

Client::Client(void)
    : fd_(-1)
    , addr_("")
    , userName_("")
    , nickName_("")
    , realName_("")
    , inBuffer_("")
    , outBuffer_("")
    , regFlags_(NONE)
    , isOperator_(false) {
}

Client::Client(int fd)
    : fd_(fd)
    , addr_("")
    , userName_("")
    , nickName_("")
    , realName_("")
    , inBuffer_("")
    , outBuffer_("")
    , regFlags_(NONE)
    , isOperator_(false) {

    struct sockaddr_in sckAddr;
    char strAddr[INET_ADDRSTRLEN];
    socklen_t addrLen = sizeof(sckAddr);

    if (::getpeername(fd_, (struct sockaddr *)&sckAddr, &addrLen) == -1)
        throw std::runtime_error("Client: socket: " + std::string(strerror(errno)));
    if (::inet_ntop(AF_INET, &sckAddr.sin_addr, strAddr, sizeof(strAddr)) == NULL)
        throw std::runtime_error("Client: socket: " + std::string(strerror(errno)));
    addr_ = std::string(strAddr);
}

Client::~Client(void) {}

// Getters
int Client::getFildes(void) const { return fd_; }
bool Client::isOperator(void) const { return isOperator_; }

bool Client::isRegistered(void) const {
    return (regFlags_ & (PASS | NICK | USER)) == (PASS | NICK | USER);
}

const std::string& Client::getAddr(void) const { return addr_; }
const std::string& Client::getRealName(void) const { return realName_; }
const std::string& Client::getUserName(void) const { return userName_; }
const std::string& Client::getNickName(void) const { return nickName_; }


// Setters
void Client::setFildes(int fd) { fd_ = fd; }
void Client::setOperator(bool state) { isOperator_ = state; }

void Client::setUserFlag(void) { regFlags_ |= USER; }
void Client::setNickFlag(void) { regFlags_ |= NICK; }
void Client::setPassFlag(void) { regFlags_ |= PASS; }

void Client::setRealName(const std::string& realName) { realName_ = realName; }
void Client::setUserName(const std::string& userName) { userName_ = userName; }
void Client::setNickName(const std::string& nickName) { nickName_ = nickName; }
