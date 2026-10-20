#ifndef SERVER_HPP
# define SERVER_HPP

# include <string>
# include <netinet/in.h>

class Server {

private:
    int port_;
    std::string pass_;
    int fd_;
    struct sockaddr_in addr_;

public:
    Server( void );
    Server( int port, const std::string& pass );

    Server( const Server& other );
    Server& operator=( const Server& other );

    ~Server( void );

    void initialize( void );

};

#endif
