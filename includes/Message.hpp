#ifndef MESSAGE_HPP
# define MESSAGE_HPP

# include <string>
# include <vector>

/*
** A parsed IRC message (RFC 2812, section 2.3.1):
**
**   [ ":" prefix SPACE ] command [ params ] CRLF
**
** The prefix is parsed but never trusted: the server stamps its own.
*/
struct Message {
    std::string prefix;
    std::string command;
    std::vector<std::string> params;

    Message();
};

bool parseMessage(const std::string& line, Message& out);
bool isValidNick(const std::string& nick);
std::string toIrcLower(const std::string& str);

#endif
