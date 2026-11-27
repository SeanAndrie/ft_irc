#ifndef SERVER_HPP
# define SERVER_HPP

# include "../includes/Client.hpp"
# include "../includes/Channel.hpp"
# include "../includes/Message.hpp"

# include <map>
# include <set>
# include <vector>
# include <string>
# include <poll.h>
# include <netinet/in.h>

class Server {

private:
    enum Status {
        BOUND,
        UNBOUND,
        LISTENING
    };

    typedef void (Server::*Handler)( Client& cli, const Message& msg );

    int port_;
    std::string pass_;
    std::string name_;
    std::string createdAt_;

    int fd_;
    struct sockaddr_in addr_;
    Status status_;

    std::map<int, Client*> clients_;
    std::map<std::string, Client*> nicks_;
    std::map<std::string, Channel*> channels_;
    std::map<std::string, Handler> handlers_;
    std::vector<struct pollfd> pfds_;

    Server( const Server& other );
    Server& operator=( const Server& other );

    // Setup
    void socket( void );
    void bind( void );
    void listen( void );
    void registerHandlers( void );

    // Event loop
    void handleClientConn( void );
    void handleClientRead( int fd, std::set<int>& toRemove );
    void handleClientWrite( int fd, std::set<int>& toRemove );

    // I/O helpers
    Client* findClient( int fd );
    void setPollEvents( int fd, short events, bool enable );
    void queue( Client& cli, const std::string& data );
    void scheduleClose( Client& cli );
    void removeClient( int fd );

    // Dispatch
    void processMessages( Client& cli );
    void handleCommand( Client& cli, const Message& msg );

    // Nick helpers
    void claimNick( Client& cli, const std::string& nick );
    void releaseNick( Client& cli );
    void maybeWelcome( Client& cli );

    // Reply helpers
    std::string userModes( const Client& cli ) const;
    bool matchesMask( const std::string& mask, const std::string& value ) const;
    bool sharesChannel( const Client& one, const Client& other ) const;
    void sendWhoEntry( Client& cli, Client& other, const std::string& channel );
    void sendWhoisChannels( Client& cli, Client& other );
    void sendTopic( Client& cli, const Channel& channel );

    // Channel helpers
    Channel* findChannel( const std::string& name );
    bool isValidChannelName( const std::string& name ) const;
    void broadcast( Channel& channel, const std::string& line, const Client* except );
    void sendNames( Channel& channel, Client& cli );
    void removeFromChannel( const std::string& key, Client& cli );
    void removeFromAllChannels( Client& cli, const std::string& reason, bool announce );

    // Replies
    std::string target( const Client& cli ) const;
    void numeric( Client& cli, const std::string& code, const std::string& text );

    // Command handlers
    void cmdPass( Client& cli, const Message& msg );
    void cmdNick( Client& cli, const Message& msg );
    void cmdUser( Client& cli, const Message& msg );
    void cmdQuit( Client& cli, const Message& msg );
    void cmdPing( Client& cli, const Message& msg );
    void cmdPong( Client& cli, const Message& msg );
    void cmdCap( Client& cli, const Message& msg );
    void cmdMode( Client& cli, const Message& msg );
    void cmdMotd( Client& cli, const Message& msg );
    void cmdLusers( Client& cli, const Message& msg );
    void cmdVersion( Client& cli, const Message& msg );
    void cmdWho( Client& cli, const Message& msg );
    void cmdWhois( Client& cli, const Message& msg );
    void cmdJoin( Client& cli, const Message& msg );
    void cmdPart( Client& cli, const Message& msg );
    void cmdPrivmsg( Client& cli, const Message& msg );
    void cmdNotice( Client& cli, const Message& msg );
    void cmdKick( Client& cli, const Message& msg );
    void cmdInvite( Client& cli, const Message& msg );
    void cmdTopic( Client& cli, const Message& msg );
    void cmdNames( Client& cli, const Message& msg );
    void cmdList( Client& cli, const Message& msg );

public:
    Server( void );
    ~Server( void );
    Server( int port, const std::string& pass );

    void init( void );
    void start( void );

};

#endif
