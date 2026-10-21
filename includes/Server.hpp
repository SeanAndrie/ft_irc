#ifndef SERVER_HPP
# define SERVER_HPP

# include <map>
# include <vector>
# include <poll.h>
# include <string>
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

    Server( const Server& other );
    Server& operator=( const Server& other );

    void socket( void );
    void bind( void );
    void listen( void );

public:
    Server( void );
    ~Server( void );
    Server( int port, const std::string& pass );

    void init( void );

};

#endif
