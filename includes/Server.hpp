#ifndef SERVER_HPP
# define SERVER_HPP

# include "../includes/Client.hpp"

# include <map>
# include <vector>
# include <string>
# include <cctype>
# include <poll.h>
# include <sstream>
# include <algorithm>
# include <netinet/in.h>

class Server {

private:
    enum Status{
        BOUND,
        UNBOUND,
        LISTENING
    };

    int port_;
    std::string pass_;

    int fd_;
    struct sockaddr_in addr_;

    Status status_;

    std::map<int, Client*> clients_;
    std::vector<struct pollfd> pfds_;

    Server( const Server& other );
    Server& operator=( const Server& other );

    void bind( void );
    void listen( void );
    void socket( void );

    void removeClient( int fd );

    void processMessages( Client* cli, std::vector<int>& toRemove );
    void handleCommand( Client* cli, std::string& raw, std::vector<int>& toRemove );

    void handleClientConn( void );
    void handleClientRead( int fd, std::vector<int>& toRemove );
    void handleClientWrite( int fd, std::vector<int>& toRemove );

public:
    Server( void );
    ~Server( void );
    Server( int port, const std::string& pass );

    void init( void );
    void start( void );

};

#endif
