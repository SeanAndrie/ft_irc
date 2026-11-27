# ft_irc — Implementation Documentation

## 1. Project overview

`ft_irc` is a single-threaded IRC server written in C++98. It implements the 42 IRC project requirements with a focus on real-client usability, especially irssi 1.4.5.

The server supports:

- Registration: `PASS`, `NICK`, `USER`
- Connection maintenance: `PING`, `PONG`, `QUIT`, `CAP`
- User information and modes: `MODE <nick>`, `WHO`, `WHOIS`, `LUSERS`, `MOTD`, `VERSION`
- Channel operations: `JOIN`, `PART`, `TOPIC`, `NAMES`, `LIST`, `MODE #chan`, `KICK`, `INVITE`
- Messaging: `PRIVMSG`, `NOTICE`
- Channel modes: `i`, `t`, `k`, `l`, `o`
- User mode: `i`

The implementation follows RFC 2812 message framing where practical, while preserving a small set of deliberate leniencies needed for irssi compatibility and for common `nc`-style testing.

---

## 2. Build and runtime

### Build

```sh
make
```

The Makefile uses explicit source and header lists:

```make
SRCS := src/main.cpp src/Server.cpp src/Client.cpp src/Channel.cpp src/Message.cpp
HDRS := includes/Client.hpp includes/Channel.hpp includes/Server.hpp includes/Message.hpp
CFLAGS := -Wall -Werror -Wextra -std=c++98 -Iincludes
```

Rules:

- `make` / `make all`
- `make clean`
- `make fclean`
- `make re`
- `make test`

### Run

```sh
./ircserv <port> <password>
```

Example:

```sh
./ircserv 6667 testpass
```

`main.cpp` validates:

- Exactly two arguments
- Port is decimal and in `[1024, 65535]`
- Password is non-empty
- Password does not begin with `:`
- Password contains no whitespace or control characters
- Password length is at most 505 bytes

`SIGPIPE` is ignored at startup so a write to a closed peer cannot terminate the process.

---

## 3. Architecture

### 3.1 Core classes

#### `Server`

`Server` owns the listening socket, all client connections, all channels, nick lookup, command dispatch, and the event loop.

Important state:

```cpp
int port_;
std::string pass_;
std::string name_;       // "ftirc.local"
std::string createdAt_;

int fd_;
struct sockaddr_in addr_;
Status status_;

std::map<int, Client*> clients_;
std::map<std::string, Client*> nicks_;
std::map<std::string, Channel*> channels_;
std::map<std::string, Handler> handlers_;
std::vector<struct pollfd> pfds_;
```

`Handler` is a member-function pointer type:

```cpp
typedef void (Server::*Handler)(Client& cli, const Message& msg);
```

Commands are registered once in `registerHandlers()` and dispatched through the `handlers_` map.

#### `Client`

`Client` stores:

- Socket file descriptor
- Peer address
- Input and output buffers
- Registration flags: `PASS`, `NICK`, `USER`
- `welcomed_`, `closing_`, `invisible_`
- Nickname, username, real name

Per-channel operator status is stored in `Channel`, not in `Client`.

#### `Channel`

`Channel` stores:

- Name
- Topic, topic setter, topic timestamp
- Channel key
- Members as `map<int, Client*>`
- Operators as `set<int>`
- Invitations as `set<int>`
- `inviteOnly_`, `topicRestricted_`
- `hasLimit_`, `userLimit_`

Channels are stored in `Server::channels_` using the RFC 1459 lowercase form of the name, so `#Room`, `#room`, and `#ROOM` refer to the same channel.

#### `Message`

`Message` holds:

- Optional prefix
- Uppercased command
- Up to 15 parameters

Parsing supports middle parameters and a final trailing parameter introduced by `:`.

---

## 4. Event loop and socket handling

The server is entirely non-blocking and single-threaded.

### 4.1 `poll()` loop

`Server::start()`:

1. Adds the listening socket to `pfds_`.
2. Calls `poll()` with timeout `-1`.
3. Iterates ready descriptors.
4. Handles one event category per descriptor:
   - Listener `POLLIN`: one `accept()`
   - Client `POLLIN`: one `recv()`
   - Client `POLLOUT`: one `send()`
   - `POLLERR`, `POLLNVAL`, `POLLHUP`: schedule/remove client
5. Removes closed clients after the event batch.

The loop uses one `poll()` call to drive listening, reading, and writing.

### 4.2 Non-blocking I/O

The listening socket and accepted sockets are set to `O_NONBLOCK` with `fcntl()`.

Constraints honored:

- One `accept()` per listener readability event
- One `recv()` per client readability event
- One `send()` per client writability event
- No `errno` inspection after `recv()` or `send()`
- `MSG_NOSIGNAL` is used for `send()`
- `SIGPIPE` is ignored in `main()`

A partial `send()` leaves the remainder in the client output buffer. Because `poll()` is level-triggered, writability is reported again until the buffer drains.

### 4.3 Buffers and cleanup

Limits:

```cpp
MAX_IN_BUFFER  = 8192
MAX_OUT_BUFFER = 65536
MAX_LINE       = 510
```

If the output buffer exceeds `MAX_OUT_BUFFER`, the client is marked closing and its queued data is discarded. If the input buffer exceeds `MAX_IN_BUFFER`, the client receives:

```irc
ERROR :Input buffer overflow
```

and is scheduled for closure.

`broadcast()` skips clients already marked closing, preventing queued data to dead or dying peers.

---

## 5. Message framing and parsing

### 5.1 Input

`Server::processMessages()` extracts newline-delimited lines from the input buffer.

Accepted:

- CRLF-delimited lines
- Bare LF-delimited lines, as a leniency for `nc`-style clients

Behavior:

- Empty lines are ignored.
- A trailing `\r` is stripped before parsing.
- Lines longer than 510 bytes are rejected with:

```irc
417 <nick> :Input line was too long
```

### 5.2 Parsing

`parseMessage()`:

1. Skips leading spaces.
2. Parses an optional `:` prefix.
3. Reads the command and uppercases it.
4. Parses up to 15 parameters.
5. Treats a parameter beginning with `:` as the trailing parameter.

Nickname validation follows RFC 2812: letters, digits, specials, and `-`, with a maximum length of 9.

Channel name validation requires:

- Length 2–50
- First character `#` or `&`
- No spaces, commas, colons, or DEL

---

## 6. Output formatting

All server-generated lines go through `Server::queue()`.

`numeric()` produces the standard shape:

```irc
:<server> <numeric> <target> <text>\r\n
```

Before registration, the target is `*` because the client may not have a nickname yet.

`capLine()` enforces the protocol line limit:

- Removes existing CR/LF
- Truncates the payload to 510 bytes
- Appends `\r\n`

This guarantees output lines are at most 510 payload bytes plus CRLF.

`sendNames()` additionally wraps long `353` replies manually so each line stays within the limit.

---

## 7. Registration

Registration completes when the client has sent valid `PASS`, `NICK`, and `USER` commands. PASS ordering is intentionally lenient: it may arrive in any order before registration completes.

On completion, `maybeWelcome()` sends:

```irc
:ftirc.local 001 <nick> :Welcome to the Internet Relay Network <nick>!<user>@<host>
:ftirc.local 002 <nick> :Your host is ftirc.local, running version 1.0
:ftirc.local 003 <nick> :This server was created <UTC timestamp>
:ftirc.local 004 <nick> ftirc.local 1.0 i iklot
:ftirc.local 005 <nick> CHANTYPES=#& PREFIX=(o)@ CHANMODES=,k,l,imt CASEMAPPING=rfc1459 NETWORK=ftirc :are supported by this server
```

The first parameter of `001` is the nickname. This is required by irssi’s `event_connected` handler.

`004` advertises:

- User modes: `i`
- Channel modes: `iklot`

`005` advertises:

- `CHANTYPES=#&`
- `PREFIX=(o)@`
- `CHANMODES=,k,l,imt`
- `CASEMAPPING=rfc1459`
- `NETWORK=ftirc`

### Registration errors

- `431`: no nickname given
- `432`: erroneous nickname
- `433`: nickname already in use
- `461`: not enough parameters
- `462`: unauthorized command because already registered
- `464`: incorrect password
- `451`: client not registered

Before registration, `451` is returned even for unknown commands, before `421`. This matches irssi’s startup probe behavior.

---

## 8. CAP handling

CAP support is intentionally minimal and single-line.

Supported:

```irc
CAP LS 302
```

Response:

```irc
:ftirc.local CAP * LS :
```

```irc
CAP LIST
```

Response:

```irc
:ftirc.local CAP * LIST :
```

```irc
CAP REQ :<caps>
```

Response:

```irc
:ftirc.local CAP * NAK :<caps>
```

`CAP END` is silently accepted.

There is no SASL, no multiline CAP LS, and no capability state machine. This is sufficient for irssi because it completes registration against an empty capability set.

---

## 9. User modes

Only user mode `i` is implemented.

State is stored in `Client::invisible_`.

It can be enabled:

- During registration with the RFC 2812 USER numeric bitmask:

```irc
USER alice 8 * :Alice
```

The bitmask is parsed numerically, so `12` (`4 + 8`) also enables `+i`.

- Leniently with `+i` in the mode field.
- After registration:

```irc
MODE alice +i
MODE alice -i
```

Queries:

```irc
MODE alice
```

Response:

```irc
:ftirc.local 221 alice +i
```

or:

```irc
:ftirc.local 221 alice +
```

Errors:

- `501 <nick> :Unknown MODE flag`
- `502 <nick> <target> :Cannot change mode for other users`

The `502` form includes the target nickname as a second parameter, matching common IRC server behavior.

Invisible users:

- Are counted separately in `LUSERS`
- Are hidden from other users’ `WHO *`
- Remain visible to themselves
- Remain visible to users who share a channel with them
- Can still be found through `WHOIS`

---

## 10. Informational commands

### MOTD

```irc
MOTD
```

Replies:

```irc
375 <nick> :- ftirc.local Message of the day -
372 <nick> :- No message of the day.
376 <nick> :End of MOTD command
```

### LUSERS

```irc
LUSERS
```

Replies:

```irc
251 <nick> :There are <visible> users and <invisible> invisible on 1 servers
255 <nick> :I have <total> clients and 1 servers
```

### VERSION

```irc
VERSION
```

Reply:

```irc
351 <nick> 1.0.0 ftirc.local :C++98 IRC server
```

### WHO

Forms:

```irc
WHO
WHO <mask>
WHO #channel
```

Replies use `352` entries followed by `315`.

Entry format:

```irc
352 <requester> <channel> <user> <host> <server> <nick> <flags> :0 <realname>
```

Flags include:

- `H` for here
- `@` for channel operator

Invisible users are hidden from `WHO #channel` unless the requester is that user or is a member of the requested channel.

### WHOIS

Forms:

```irc
WHOIS
WHOIS <nick>
WHOIS [<target>] <nick>
```

Replies:

```irc
431 <nick> :No nickname given
401 <nick> :No such nick/channel
311 <requester> <nick> <user> <host> * :<realname>
312 <requester> <nick> ftirc.local :IRC server
319 <requester> <nick> :@#chan #other
318 <requester> <nick> :End of /WHOIS list.
```

`319` is omitted when the target is not on any channel.

---

## 11. Channels

### 11.1 JOIN

```irc
JOIN #room
JOIN #room key
JOIN #a,#b
JOIN 0
```

On successful join:

1. The channel is created if needed.
2. The creator becomes operator.
3. The client is added to the channel.
4. All members receive:

```irc
:<prefix> JOIN <channel>
```

5. The joining client receives topic information:
   - `331` if no topic
   - `332` and `333` if a topic exists
6. The joining client receives `353` name lines and one `366`:

```irc
353 <nick> = <channel> :@alice bob
366 <nick> <channel> :End of /NAMES list.
```

`366` uses the real channel name, not `*`, because irssi uses it to mark the channel as joined.

Join errors:

- `471`: channel is full
- `473`: invite-only channel
- `475`: bad channel key
- `476`: bad channel mask

### 11.2 PART

```irc
PART #room
PART #room :reason
```

Broadcasts:

```irc
:<prefix> PART <channel> :<reason>
```

Errors:

- `403`: no such channel
- `442`: requester is not on the channel

When the last member leaves, the channel object is deleted. Otherwise, an operator is promoted if the departing user was the last operator.

### 11.3 TOPIC

Query:

```irc
TOPIC #room
```

Replies:

```irc
331 <nick> #room :No topic is set
332 <nick> #room :<topic>
333 <nick> #room <setter-prefix> <unix-time>
```

Setting:

```irc
TOPIC #room :new topic
```

Broadcasts:

```irc
:<prefix> TOPIC #room :new topic
```

Topic metadata is stored with the setter’s client prefix and the Unix timestamp at set time.

Restrictions:

- The client must be on the channel.
- If `+t` is set, only operators may change the topic.

A non-member may query the topic.

### 11.4 NAMES

```irc
NAMES
NAMES #room
NAMES #a,#b
```

Emits one or more `353` lines, followed by one `366` per found channel.

If no channel is found, the server emits:

```irc
366 <nick> * :End of /NAMES list.
```

### 11.5 LIST

```irc
LIST
```

Replies:

```irc
321 <nick> :Channel list
322 <nick> <channel> <member-count> :<topic>
323 <nick> :End of LIST
```

`LIST` ignores mask arguments.

---

## 12. Channel modes

### 12.1 Query

```irc
MODE #room
```

Reply:

```irc
324 <nick> #room +<modes> <args>
```

The key is shown as `*` to non-members.

Ban-list queries are handled as an empty list:

```irc
MODE #room b
```

Reply:

```irc
368 <nick> #room :End of channel ban list
```

This avoids a spurious `472` when irssi queries bans after joining.

### 12.2 Supported modes

| Mode | Meaning | Parameter |
|---|---|---|
| `i` | invite-only | none |
| `t` | topic restricted to operators | none |
| `k` | channel key | required when setting |
| `l` | user limit | required when setting |
| `o` | operator status | nickname |

Examples:

```irc
MODE #room +i
MODE #room -t
MODE #room +k secret
MODE #room -k
MODE #room +l 10
MODE #room -l
MODE #room +o bob
MODE #room -o bob
```

Changes are broadcast as a single line:

```irc
:<prefix> MODE #room <-modes> <args>
```

Errors:

- `403`: no such channel
- `441`: target user not on channel
- `442`: requester not on channel
- `461`: not enough parameters
- `472`: unknown channel mode character
- `482`: channel operator privilege required
- `696`: invalid mode parameter

Keys are capped at 23 characters. User limits must be positive integers.

### 12.3 Operator preservation

If `MODE -o` removes the final operator from a populated channel, another member is promoted automatically.

If the target is the only member, the self-deop is ignored so the channel cannot become unmanaged.

Operator cleanup also occurs on `PART`, `QUIT`, and `KICK`.

---

## 13. Messaging

### PRIVMSG

```irc
PRIVMSG <target> :<text>
```

Targets may be users or channels.

Errors:

- `401`: no such nick/channel
- `403`: no such channel
- `404`: cannot send to channel
- `411`: no recipient
- `412`: no text

### NOTICE

```irc
NOTICE <target> :<text>
```

NOTICE intentionally does not generate automatic errors for unknown targets, following common IRC behavior.

---

## 14. KICK and INVITE

### KICK

```irc
KICK #room bob :reason
```

Requires the sender to be a channel operator.

Broadcasts:

```irc
:<prefix> KICK #room bob :reason
```

The kicked client is removed from the channel immediately.

### INVITE

```irc
INVITE bob #room
```

The invited client receives:

```irc
:<prefix> INVITE bob #room
```

The inviter receives:

```irc
341 <inviter> bob #room
```

This `341` parameter order intentionally follows irssi’s `event_sent_invite` handler, even though RFC 2812 lists `<channel> <nick>`.

---

## 15. irssi compatibility decisions

Several choices were made specifically for irssi 1.4.5:

1. **Valid server hostname**
   - The server name is `ftirc.local`, not `ft_irc`.

2. **RFC-shaped `001`**
   - The first numeric parameter is the nickname.

3. **ISUPPORT in `005`**
   - Advertises channel types, prefix, channel modes, casemapping, and network.

4. **Single-line CAP**
   - Prevents irssi from waiting for a multiline CAP response.

5. **Early `451`**
   - irssi sends `JOIN :` before registration; it receives `451` and continues.

6. **USER mode bit 8**
   - irssi sends `USER user 8 * :realname`; the server enables `+i`.

7. **Post-registration `MODE alice +i`**
   - irssi sends this after `001` when usermode is configured. The server accepts it and replies `221`.

8. **Middle parameters**
   - `JOIN`, `NICK`, and `INVITE` client-facing messages use middle parameters, not trailing parameters.

9. **Per-channel `366` on JOIN**
   - irssi’s `event_end_of_names()` requires a real channel name to mark the channel joined.

10. **Empty ban list**
   - `MODE #chan b` returns `368` instead of `472`.

The real irssi smoke test verified:

- Registration
- `001`–`005`
- Automatic `+i`
- Join, names, topic, list, invite, op, kick, part
- WHO and WHOIS
- MOTD, LUSERS, VERSION
- Private messaging
- Quiet handling of bans

---

## 16. Testing

### 16.1 Socket test suite

`make test` runs `tests/test_irc.py`, which starts the server on a free port and exercises 30 scenarios:

- Registration and numeric format
- irssi handshake simulation
- Password and registration errors
- Nick errors, case mapping, and case-only changes
- RST handling, bare LF, split packets, and overlong lines
- Pre-registration command ordering
- MOTD, LUSERS, VERSION, WHO, WHOIS
- User modes and USER bitmask
- Invisible visibility rules
- Channel join, part, topic, list, names
- Channel modes and key handling
- Invite and kick permissions
- Last-op promotion and sole-operator protection
- Output line capping

Current result:

```text
30 passed, 0 failed
```

### 16.2 Additional verification

The implementation was also verified with:

- `-pedantic-errors`
- AddressSanitizer and UndefinedBehaviorSanitizer
- `git diff --check`
- Idle CPU check: zero CPU ticks while waiting in `poll()`
- Real irssi 1.4.5 two-client smoke test with rawlogs

---

## 17. Deliberate deviations and limitations

### Leniencies

- Bare LF input is accepted.
- Overlong input lines get `417` instead of being processed.
- PASS may arrive in any order before registration.
- Unknown commands before registration get `451`, not `421`.
- CAP replies are single-line.
- `341` uses `<nick> <channel>` for irssi.
- `502` includes the target nickname in modern-server style.

### Not implemented

- SASL
- WHOX
- AWAY
- Multiline CAP
- Server-to-server links
- TLS
- Channel bans as a real list
- Voice mode `+v`
- Secret/private channel modes
- Message rate limiting
- Channel persistence
- Comma-separated `WHOIS` masks
- `LIST` mask filtering
- Full user/host wildcard matching for `WHO`

Bans are reported as an empty list only to keep irssi quiet.

---

## 18. File map

| File | Purpose |
|---|---|
| `src/main.cpp` | Argument validation, SIGPIPE handling, server startup |
| `src/Server.cpp` | Event loop, command handlers, numerics, I/O, channels |
| `includes/Server.hpp` | Server state, handler declarations, helper declarations |
| `src/Client.cpp` | Client state and buffer accessors |
| `includes/Client.hpp` | Client fields and API |
| `src/Channel.cpp` | Channel state and membership helpers |
| `includes/Channel.hpp` | Channel fields and API |
| `src/Message.cpp` | RFC 2812 parser, nickname grammar, casemapping |
| `includes/Message.hpp` | Message structure |
| `tests/test_irc.py` | Python socket-level test suite |
| `README.md` | User-facing build and compatibility documentation |

---

## 19. Evaluation-ready summary

This implementation satisfies the project constraints:

- C++98 with `-Wall -Wextra -Werror`
- Explicit Makefile source and header lists
- One `poll()` loop
- Non-blocking sockets
- One `accept()`, `recv()`, and `send()` per event
- No `errno` use after `recv()` or `send()`
- CRLF output
- 510-byte output line cap
- Real channel support
- Real irssi compatibility
- Comprehensive automated tests

The main design goal was to remain strict enough for RFC-shaped replies while preserving the small practical leniencies required by real clients and by the test harness.
