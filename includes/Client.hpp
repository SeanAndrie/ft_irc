#ifndef CLIENT_HPP
# define CLIENT_HPP

# include <string>

class Client {

private:
    int fd_;
    std::string addr_;

    std::string userName_;
    std::string nickName_;
    std::string realName_;

    std::string inBuffer_;
    std::string outBuffer_;

    enum RegState {
        NONE = 0,
        NICK = 1 << 0,
        USER = 1 << 1,
        PASS = 1 << 2
    };

    unsigned int regFlags_;
    bool isOperator_;
    bool closing_;
    bool welcomed_;
    bool invisible_;

    Client( const Client& other );
    Client& operator=( const Client& other );

public:
    Client( void );
    Client( int fd, const std::string& addr );
    ~Client( void );

    // Getters
    int getFildes( void ) const;
    bool isOperator( void ) const;
    bool isRegistered( void ) const;
    bool isClosing( void ) const;
    bool isWelcomed( void ) const;
    bool isInvisible( void ) const;

    bool hasNick( void ) const;
    bool hasUser( void ) const;
    bool hasPass( void ) const;

    const std::string& getAddr( void ) const;
    const std::string& getUserName( void ) const;
    const std::string& getNickName( void ) const;
    const std::string& getRealName( void ) const;

    std::string getPrefix( void ) const;

    // Setters
    void setFildes( int fd );
    void setOperator( bool state );
    void setClosing( bool state );
    void setWelcomed( bool state );
    void setInvisible( bool state );

    void setRealName( const std::string& realName );
    void setUserName( const std::string& userName );
    void setNickName( const std::string& nickName );

    void setUserFlag( void );
    void setPassFlag( void );
    void setNickFlag( void );

    // Buffer Management
    std::string& getInBuffer( void );
    std::string& getOutBuffer( void );
    const std::string& getInBuffer( void ) const;
    const std::string& getOutBuffer( void ) const;

    void appendInBuffer( const std::string& data );
    void appendOutBuffer( const std::string& data );

    void clearInBuffer( void );
    void clearOutBuffer( void );

    void eraseInBuffer( std::size_t pos, std::size_t len );
    void eraseOutBuffer( std::size_t pos, std::size_t len );

};

#endif
