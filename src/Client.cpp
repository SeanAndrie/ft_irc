#include "../includes/Client.hpp"

Client::Client(void)
    : fd_(-1)
    , addr_("")
    , userName_("")
    , nickName_("")
    , realName_("")
    , inBuffer_("")
    , outBuffer_("")
    , regFlags_(NONE)
    , isOperator_(false)
    , closing_(false)
    , welcomed_(false)
    , invisible_(false) {
}

Client::Client(int fd, const std::string& addr)
    : fd_(fd)
    , addr_(addr)
    , userName_("")
    , nickName_("")
    , realName_("")
    , inBuffer_("")
    , outBuffer_("")
    , regFlags_(NONE)
    , isOperator_(false)
    , closing_(false)
    , welcomed_(false)
    , invisible_(false) {
}

Client::~Client(void) {}

// Getters
int Client::getFildes(void) const { return fd_; }
bool Client::isOperator(void) const { return isOperator_; }

bool Client::isRegistered(void) const {
    return (regFlags_ & (PASS | NICK | USER)) == (PASS | NICK | USER);
}

bool Client::isClosing(void) const { return closing_; }
bool Client::isWelcomed(void) const { return welcomed_; }
bool Client::isInvisible(void) const { return invisible_; }

bool Client::hasNick(void) const { return (regFlags_ & NICK) != 0; }
bool Client::hasUser(void) const { return (regFlags_ & USER) != 0; }
bool Client::hasPass(void) const { return (regFlags_ & PASS) != 0; }

const std::string& Client::getAddr(void) const { return addr_; }
const std::string& Client::getRealName(void) const { return realName_; }
const std::string& Client::getUserName(void) const { return userName_; }
const std::string& Client::getNickName(void) const { return nickName_; }

std::string Client::getPrefix(void) const {
    std::string nick = nickName_.empty() ? "*" : nickName_;
    std::string user = userName_.empty() ? "~" : userName_;
    return nick + "!" + user + "@" + addr_;
}

// Setters
void Client::setFildes(int fd) { fd_ = fd; }
void Client::setOperator(bool state) { isOperator_ = state; }
void Client::setClosing(bool state) { closing_ = state; }
void Client::setWelcomed(bool state) { welcomed_ = state; }
void Client::setInvisible(bool state) { invisible_ = state; }

void Client::setUserFlag(void) { regFlags_ |= USER; }
void Client::setNickFlag(void) { regFlags_ |= NICK; }
void Client::setPassFlag(void) { regFlags_ |= PASS; }

void Client::setRealName(const std::string& realName) { realName_ = realName; }
void Client::setUserName(const std::string& userName) { userName_ = userName; }
void Client::setNickName(const std::string& nickName) { nickName_ = nickName; }

// Buffer Management
std::string& Client::getInBuffer(void) { return inBuffer_; }
const std::string& Client::getInBuffer(void) const { return inBuffer_; }

std::string& Client::getOutBuffer(void) { return outBuffer_; }
const std::string& Client::getOutBuffer(void) const { return outBuffer_; }

void Client::appendInBuffer(const std::string& s) { inBuffer_ += s; }
void Client::appendOutBuffer(const std::string& s) { outBuffer_ += s; }

void Client::clearInBuffer(void) { inBuffer_.clear(); }
void Client::clearOutBuffer(void) { outBuffer_.clear(); }

void Client::eraseInBuffer(std::size_t pos, std::size_t len) { inBuffer_.erase(pos, len); }
void Client::eraseOutBuffer(std::size_t pos, std::size_t len) { outBuffer_.erase(pos, len); }
