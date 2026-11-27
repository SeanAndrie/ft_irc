#ifndef CHANNEL_HPP
# define CHANNEL_HPP

# include <map>
# include <set>
# include <string>

class Client;

class Channel {

private:
    std::string name_;
    std::string topic_;
    std::string topicSetter_;
    unsigned long topicTime_;
    std::string key_;
    std::map<int, Client*> members_;
    std::set<int> operators_;
    std::set<int> invitations_;
    bool inviteOnly_;
    bool topicRestricted_;
    bool hasLimit_;
    std::size_t userLimit_;

    Channel( const Channel& other );
    Channel& operator=( const Channel& other );

public:
    explicit Channel( const std::string& name );
    ~Channel( void );

    const std::string& getName( void ) const;
    const std::string& getTopic( void ) const;
    const std::string& getTopicSetter( void ) const;
    unsigned long getTopicTime( void ) const;
    const std::string& getKey( void ) const;
    std::size_t getUserLimit( void ) const;
    bool isInviteOnly( void ) const;
    bool isTopicRestricted( void ) const;
    bool hasLimit( void ) const;
    bool isEmpty( void ) const;
    bool isFull( void ) const;
    bool hasMember( int fd ) const;
    bool isOperator( int fd ) const;
    bool hasOperators( void ) const;
    bool isInvited( int fd ) const;

    const std::map<int, Client*>& getMembers( void ) const;
    bool addMember( Client& client, bool makeOperator );
    bool removeMember( int fd );
    void setOperator( int fd, bool enabled );
    void promoteFirstMember( void );

    void setTopic( const std::string& topic, const std::string& setter,
        unsigned long setTime );
    void setKey( const std::string& key );
    void setInviteOnly( bool enabled );
    void setTopicRestricted( bool enabled );
    void setUserLimit( std::size_t limit );
    void clearUserLimit( void );

    void addInvitation( int fd );
    void removeInvitation( int fd );
};

#endif
