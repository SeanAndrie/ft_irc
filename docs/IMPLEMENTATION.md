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

### Component documentation

Class-level implementation notes are split into separate documents:

- [`Server.md`](Server.md) — event loop, networking syscalls, dispatch, command handlers
- [`Client.md`](Client.md) — per-connection state, registration flags, buffers
- [`Channels.md`](Channels.md) — membership, topics, modes, invitations
- [`Message.md`](Message.md) — RFC 2812 parsing, nickname validation, casemapping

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

## 15. irssi compatibility decisions and implementation steps

irssi 1.4.5 was treated as the reference client. The server was adjusted at both the protocol and implementation levels so a real irssi session completes cleanly without manual repair commands.

### 15.1 Representative handshake

The exact packet boundaries vary, but the observed logical exchange is:

```text
C -> S   CAP LS 302
C -> S   JOIN :                         (early probe)
S -> C   :ftirc.local CAP * LS :

C -> S   CAP END
C -> S   PASS testpass
C -> S   NICK alice
C -> S   USER alice alice 127.0.0.1 :Alice
S -> C   :ftirc.local 451 * :You have not registered
S -> C   :ftirc.local 001 alice :Welcome to the Internet Relay Network alice!alice@127.0.0.1
S -> C   :ftirc.local 002 alice :Your host is ftirc.local, running version 1.0
S -> C   :ftirc.local 003 alice :This server was created <UTC timestamp>
S -> C   :ftirc.local 004 alice ftirc.local 1.0 i iklot
S -> C   :ftirc.local 005 alice CHANTYPES=#& PREFIX=(o)@ CHANMODES=,k,l,imt CASEMAPPING=rfc1459 NETWORK=ftirc :are supported by this server

C -> S   MODE alice +i
S -> C   :ftirc.local 221 alice +i

C -> S   JOIN #room
S -> C   :alice!alice@127.0.0.1 JOIN #room
S -> C   :ftirc.local 331 alice #room :No topic is set
S -> C   :ftirc.local 353 alice = #room :@alice
S -> C   :ftirc.local 366 alice #room :End of /NAMES list.

C -> S   MODE #room b
S -> C   :ftirc.local 368 alice #room :End of channel ban list
```

### 15.2 Compatibility matrix

| irssi behavior | Server implementation | Why it matters | Implementation location |
|---|---|---|---|
| Rejects hostnames with `_` | Server name is `ftirc.local` | `ft_irc` is not a valid hostname for IRC identity checks | `Server` constructors (`name_`) |
| Reads nick from the first `001` parameter | `001` starts with `<nick>` | irssi's `event_connected` uses that parameter to finalize registration | `Server::maybeWelcome()` / `Server::numeric()` |
| Sends `CAP LS 302` before registration | `CAP` is pre-registration-safe | Client must not receive `451` for capability negotiation | `isPreRegistrationCommand()` / `Server::cmdCap()` |
| Expects CAP answers to terminate on one line | Replies are `CAP * LS :`, `LIST :`, `NAK :...` | A multiline CAP state machine is not implemented | `Server::cmdCap()` / `capLine()` |
| Sends an early `JOIN :` probe | `451` is emitted before `421` | irssi tolerates the correct "not registered" error but not an unknown-command error | `Server::handleCommand()` |
| Sends a USER mode field and/or post-registration `MODE +i` | Numeric bit 8 is parsed into `invisible_ = true`; non-numeric mode words are tolerated | irssi configurations differ; the smoke log showed `USER alice alice 127.0.0.1 :Alice` followed by `MODE alice +i` | `hasInvisibleUserMode()` / `Server::cmdUser()` / `Server::cmdMode()` |
| Receives `221` after requesting `+i` | User-mode branch returns the current mode string | Without `221`, irssi shows a failed mode change | `Server::cmdMode()` / `userModes()` |
| Parses `JOIN`, `NICK`, and `INVITE` from middle parameters | Client-facing lines have no trailing colon | A trailing parameter changes irssi's display and event handling | `cmdJoin()`, `cmdNick()`, `cmdInvite()` |
| Needs a real channel name in `366` | JOIN emits `366 <channel>`; bare `NAMES` with no match uses `366 *` | irssi's `event_end_of_names()` marks the channel joined only when the name matches | `Server::sendNames()`, `cmdJoin()`, `cmdNames()` |
| Queries bans after joining | `MODE #chan b` returns empty-list `368` | Prevents a spurious `472` in the channel window | `Server::cmdMode()` |
| Parses invite acknowledgement with `<nick> <channel>` | `341` uses irssi's order | RFC 2812 lists `<channel> <nick>`, but irssi's `event_sent_invite` expects the reverse | `Server::cmdInvite()` |
| Needs ISUPPORT for channel features | `005` advertises `CHANTYPES`, `PREFIX`, `CHANMODES`, `CASEMAPPING`, `NETWORK` | Tells irssi which prefixes and modes are valid | `Server::maybeWelcome()` |
| Requires CRLF and bounded lines | Every queued line is capped at 510 payload bytes plus `\r\n` | Prevents client parser errors on long topics/names | `Server::queue()` / `capLine()` |
| Headless `/list` does not always send a command | README documents `/quote list` | Lets a tester still exercise the `321`/`322`/`323` flow | `README.md` / `Server::cmdList()` |

### 15.3 Implementation steps taken

1. Registered `CAP` alongside `PASS`, `NICK`, `USER`, `QUIT`, `PING`, and `PONG` as pre-registration-safe.
2. Kept CAP replies empty, single-line, and free of SASL capability advertisement.
3. Parsed the USER mode field as a decimal bitmask before falling back to a lenient `+i` substring check, and kept the post-registration `MODE <nick> +i` path for the irssi configuration observed in the smoke log.
4. Made `maybeWelcome()` idempotent with `Client::welcomed_` so duplicate registration commands do not resend numerics.
5. Built every outgoing prefix from `Client::getPrefix()` instead of trusting an input prefix.
6. Stored nicknames and channels under `toIrcLower()` keys to honour `CASEMAPPING=rfc1459`.
7. Wrapped long `353` name lists manually in `sendNames()` while still emitting one `366` per found channel.
8. Added the empty-ban-list shortcut before membership/operator checks so irssi's query succeeds even immediately after join.
9. Deliberately ordered `341` parameters for irssi rather than RFC 2812.
10. Routed all replies through `numeric()` and `queue()` to guarantee CRLF and the 510-byte payload cap.

### 15.4 Verification

- `tests/test_irc.py` includes an irssi handshake simulation and 29 other socket-level tests.
- A real irssi 1.4.5 two-client smoke test verified registration, `001`–`005`, the post-registration `+i` request, JOIN/NAMES/TOPIC, LIST via `/quote list`, WHO, WHOIS, INVITE, PRIVMSG, OP, PART, and QUIT.
- Rawlogs showed no unexpected post-registration numerics and no `472` from ban-list queries.
- Reverse-side commands such as `/list` were documented in `README.md` because headless irssi did not emit them automatically.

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
