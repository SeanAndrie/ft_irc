#include "../includes/Message.hpp"

Message::Message(void)
    : prefix("")
    , command("")
    , params() {
}

static bool isLetter(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

// RFC 2812 special = %x5B-60 / %x7B-7D  ->  [ ] \ ` _ ^ { | }
static bool isSpecial(char c) {
    return (c >= '[' && c <= '`') || (c >= '{' && c <= '}');
}

static std::string toUpper(const std::string& str) {
    std::string out(str);
    for (std::size_t i = 0; i < out.size(); i++) {
        unsigned char c = static_cast<unsigned char>(out[i]);
        if (c >= 'a' && c <= 'z')
            out[i] = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

/*
** nickname = ( letter / special ) *8( letter / digit / special / "-" )
** No wildcards: '*' and '?' are not part of the grammar.
*/
bool isValidNick(const std::string& nick) {
    if (nick.empty() || nick.size() > 9)
        return false;
    if (!isLetter(nick[0]) && !isSpecial(nick[0]))
        return false;
    for (std::size_t i = 1; i < nick.size(); i++) {
        char c = nick[i];
        if (!isLetter(c) && !isDigit(c) && !isSpecial(c) && c != '-')
            return false;
    }
    return true;
}

/*
** RFC 2812, section 2.2: casemapping is ASCII A-Z/a-z plus
** {}|^ as the lower-case equivalents of []\~.
*/
std::string toIrcLower(const std::string& str) {
    std::string out(str);
    for (std::size_t i = 0; i < out.size(); i++) {
        unsigned char c = static_cast<unsigned char>(out[i]);
        if (c >= 'A' && c <= 'Z')
            out[i] = static_cast<char>(c - 'A' + 'a');
        else if (c == '[')
            out[i] = '{';
        else if (c == ']')
            out[i] = '}';
        else if (c == '\\')
            out[i] = '|';
        else if (c == '~')
            out[i] = '^';
    }
    return out;
}

bool parseMessage(const std::string& line, Message& out) {
    out = Message();

    std::size_t i = 0;

    // Skip leading spaces (SPACE only, per RFC 2812)
    while (i < line.size() && line[i] == ' ')
        i++;

    // Optional prefix; parsed and discarded by the caller
    if (i < line.size() && line[i] == ':') {
        i++;
        std::size_t start = i;
        while (i < line.size() && line[i] != ' ')
            i++;
        out.prefix = line.substr(start, i - start);
    }

    while (i < line.size() && line[i] == ' ')
        i++;

    std::size_t start = i;
    while (i < line.size() && line[i] != ' ')
        i++;
    if (i == start)
        return false;
    out.command = toUpper(line.substr(start, i - start));

    // params = *14( SPACE middle ) [ SPACE ":" trailing ]
    while (i < line.size()) {
        while (i < line.size() && line[i] == ' ')
            i++;
        if (i >= line.size())
            break;
        if (out.params.size() >= 15)
            break;
        if (line[i] == ':') {
            out.params.push_back(line.substr(i + 1));
            break;
        }
        start = i;
        while (i < line.size() && line[i] != ' ')
            i++;
        out.params.push_back(line.substr(start, i - start));
    }

    return !out.command.empty();
}
