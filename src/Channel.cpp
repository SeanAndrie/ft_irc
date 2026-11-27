#include "../includes/Channel.hpp"
#include "../includes/Client.hpp"

Channel::Channel(const std::string& name)
    : name_(name)
    , topic_("")
    , topicSetter_("*")
    , topicTime_(0)
    , key_("")
    , members_()
    , operators_()
    , invitations_()
    , inviteOnly_(false)
    , topicRestricted_(false)
    , hasLimit_(false)
    , userLimit_(0) {
}

Channel::~Channel(void) {
}

const std::string& Channel::getName(void) const { return name_; }
const std::string& Channel::getTopic(void) const { return topic_; }
const std::string& Channel::getTopicSetter(void) const { return topicSetter_; }
unsigned long Channel::getTopicTime(void) const { return topicTime_; }
const std::string& Channel::getKey(void) const { return key_; }
std::size_t Channel::getUserLimit(void) const { return userLimit_; }
bool Channel::isInviteOnly(void) const { return inviteOnly_; }
bool Channel::isTopicRestricted(void) const { return topicRestricted_; }
bool Channel::hasLimit(void) const { return hasLimit_; }
bool Channel::isEmpty(void) const { return members_.empty(); }
bool Channel::isFull(void) const { return hasLimit_ && members_.size() >= userLimit_; }

bool Channel::hasMember(int fd) const {
    return members_.find(fd) != members_.end();
}

bool Channel::isOperator(int fd) const {
    return operators_.find(fd) != operators_.end();
}

bool Channel::hasOperators(void) const {
    return !operators_.empty();
}

bool Channel::isInvited(int fd) const {
    return invitations_.find(fd) != invitations_.end();
}

const std::map<int, Client*>& Channel::getMembers(void) const {
    return members_;
}

bool Channel::addMember(Client& client, bool makeOperator) {
    int fd = client.getFildes();
    if (members_.find(fd) != members_.end())
        return false;
    members_[fd] = &client;
    if (makeOperator)
        operators_.insert(fd);
    return true;
}

bool Channel::removeMember(int fd) {
    std::map<int, Client*>::iterator it = members_.find(fd);
    if (it == members_.end())
        return false;
    members_.erase(it);
    operators_.erase(fd);
    invitations_.erase(fd);
    return true;
}

void Channel::setOperator(int fd, bool enabled) {
    if (!hasMember(fd))
        return ;
    if (enabled)
        operators_.insert(fd);
    else
        operators_.erase(fd);
}

void Channel::promoteFirstMember(void) {
    if (operators_.empty() && !members_.empty())
        operators_.insert(members_.begin()->first);
}

void Channel::setTopic(const std::string& topic, const std::string& setter,
        unsigned long setTime) {
    topic_ = topic;
    topicSetter_ = setter;
    topicTime_ = setTime;
}
void Channel::setKey(const std::string& key) { key_ = key; }
void Channel::setInviteOnly(bool enabled) { inviteOnly_ = enabled; }
void Channel::setTopicRestricted(bool enabled) { topicRestricted_ = enabled; }

void Channel::setUserLimit(std::size_t limit) {
    userLimit_ = limit;
    hasLimit_ = true;
}

void Channel::clearUserLimit(void) {
    userLimit_ = 0;
    hasLimit_ = false;
}

void Channel::addInvitation(int fd) {
    invitations_.insert(fd);
}

void Channel::removeInvitation(int fd) {
    invitations_.erase(fd);
}
