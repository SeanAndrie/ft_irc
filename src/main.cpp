#include "../includes/Server.hpp"

#include <string>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

/* Validation per RFC 2812 message grammar
**
** Generally must be non-empty
**
** Port:
**  - Decimal
**  - Permitted range [1024, 65535]
**
** Pass:
**  - No leading colon (:)
**  - No whitespace or control characters
**  - Must <= 505 characters
*/

static void parsePort(const std::string& sPort, int& iPort) {
    if (sPort.empty())
        throw std::invalid_argument("Port is unspecified. Please provide a port number.");

    if (sPort.find_first_of(" \n\r") != std::string::npos)
        throw std::invalid_argument("Port must not include spaces");

    errno = 0;
    char *end = NULL;
    long lPort = std::strtol(sPort.c_str(), &end, 10);
    if (end == sPort.c_str() || *end != '\0')
        throw std::invalid_argument("Port must be a decimal number.");
    if (errno == ERANGE || lPort < 1024 || lPort > 65535)
        throw std::out_of_range("Port is out of range [1024, 65535].");

    iPort = lPort;
}

static void validatePass(const std::string& sPass) {
    if (sPass.empty())
        throw std::invalid_argument("Password is unspecified. Please provide a password.");
    if (sPass[0] == ':')
        throw std::invalid_argument("Password must not lead with a colon.");
    if (sPass.find_first_of(" \t\n\r\v\f") != std::string::npos)
        throw std::invalid_argument("Password must not contain whitespace or control characters.");
    if (sPass.length() > 505)
        throw std::out_of_range("Password exceeds maximum length of 505 characters.");
}

int main(int ac, char **av) {
    // A send() to a closed peer must not terminate the server
    std::signal(SIGPIPE, SIG_IGN);

    if (ac != 3) {
        std::cerr << "Usage: " << av[0] << " <port> <password>" << std::endl;
        return 1;
    }

    std::string sPort(av[1]),
                pass(av[2]);
    int iPort;

    try {
        parsePort(sPort, iPort);
        validatePass(pass);

        Server s(iPort, pass);
        s.init();
        s.start();
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }

    return 0;
}
