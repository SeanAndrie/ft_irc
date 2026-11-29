# Server component

## 1. Role in the project

`Server` is the coordinator of the whole IRC server. It owns:

- The listening socket and every accepted client connection
- The single `poll()` event loop
- The client, nickname, and channel registries
- The command-handler table
- Reply construction and output queueing
- Registration state transitions

It contains no business logic that belongs to a single client or channel: per-connection state lives in `Client`, and per-channel state lives in `Channel`. The server binds them together and decides which handler runs for each incoming line.

Related files:

- `includes/Server.hpp`
- `src/Server.cpp`
- High-level overview: [`IMPLEMENTATION.md`](IMPLEMENTATION.md)

---

## 2. Class breakdown

### 2.1 Nested types

```cpp
enum Status {
    BOUND,
    UNBOUND,
    LISTENING
};

typedef void (Server::*Handler)(Client& cli, const Message& msg);
```

`Status` tracks setup progress. `Handler` is a pointer-to-member-function type used by the dispatch table.

### 2.2 Private data members

| Member | Type | Purpose |
|---|---|---|
| `port_` | `int` | Configured listening port |
| `pass_` | `std::string` | Server password required by `PASS` |
| `name_` | `std::string` | Server hostname, always `ftirc.local` |
| `createdAt_` | `std::string` | UTC startup time used by numeric `003` |
| `fd_` | `int` | Listening socket descriptor, `-1` when closed |
| `addr_` | `struct sockaddr_in` | Listening address (`INADDR_ANY`) |
| `status_` | `Status` | Setup/lifecycle state |
| `clients_` | `std::map<int, Client*>` | File-descriptor → client ownership map |
| `nicks_` | `std::map<std::string, Client*>` | RFC-lowercased nickname → client lookup |
| `channels_` | `std::map<std::string, Channel*>` | RFC-lowercased channel name → channel ownership map |
| `handlers_` | `std::map<std::string, Handler>` | Uppercased command → member handler |
| `pfds_` | `std::vector<struct pollfd>` | Descriptor set passed to `poll()` |

The copy constructor and copy assignment operator are declared private and not implemented, because the class owns raw pointers and file descriptors.

### 2.3 Public API

| Function | Purpose |
|---|---|
| `Server(void)` | Default constructor; port `0`, empty password, `UNBOUND` |
| `Server(int port, const std::string& pass)` | Configured constructor; sets `ftirc.local` and startup time |
| `~Server(void)` | Closes every client socket, deletes clients and channels, closes listener |
| `void init(void)` | Registers handlers, creates and configures the listener |
| `void start(void)` | Runs the blocking `poll()` event loop forever |

### 2.4 Setup helpers

| Function | Purpose |
|---|---|
| `registerHandlers()` | Fills `handlers_` with all 22 command handlers |
| `socket()` | Creates an IPv4 TCP socket, enables `SO_REUSEADDR`, sets `O_NONBLOCK` |
| `bind()` | Binds to `INADDR_ANY:port_`, sets `BOUND` |
| `listen()` | Starts listening with `SOMAXCONN`, sets `LISTENING` |

`init()` enforces ordering by throwing if the server is not `UNBOUND`.

### 2.5 Event-loop helpers

| Function | Purpose |
|---|---|
| `handleClientConn()` | Accepts one pending connection and creates a `Client` |
| `handleClientRead(fd, toRemove)` | Performs one `recv()`, appends bytes, processes complete lines |
| `handleClientWrite(fd, toRemove)` | Performs one `send()` from the output buffer |
| `removeClient(fd)` | Removes a client from registries/channels and closes its fd |

Removal is deferred through `std::set<int> toRemove` so the `pfds_` vector is not mutated while being iterated.

### 2.6 I/O helpers

| Function | Purpose |
|---|---|
| `findClient(fd)` | Looks up a client by descriptor |
| `setPollEvents(fd, events, enable)` | Adds/removes `POLLIN` or `POLLOUT` bits for a descriptor |
| `queue(cli, data)` | Splits data on `\n`, caps each line, appends to the output buffer |
| `scheduleClose(cli)` | Marks closing, stops reading, keeps writing only if output remains |

Output limits:

- `MAX_LINE = 510` payload bytes per line
- `MAX_IN_BUFFER = 8192` bytes before input overflow
- `MAX_OUT_BUFFER = 65536` bytes before output overflow

`queue()` passes every line through `capLine()`, which strips existing CRLF, truncates to 510 bytes, and appends a fresh `\r\n`.

### 2.7 Dispatch helpers

| Function | Purpose |
|---|---|
| `processMessages(cli)` | Extracts newline-delimited lines from `inBuffer_` |
| `handleCommand(cli, msg)` | Applies registration gating, then calls the handler |

Pre-registration commands are `PASS`, `NICK`, `USER`, `QUIT`, `PING`, `PONG`, and `CAP`. Every other command receives numeric `451` before the unknown-command check, so clients see `451` instead of `421` while handshaking.

### 2.8 Nick and welcome helpers

| Function | Purpose |
|---|---|
| `claimNick(cli, nick)` | Releases the old key, stores the new nick, inserts into `nicks_` |
| `releaseNick(cli)` | Removes the client's current RFC-lowercased key from `nicks_` |
| `maybeWelcome(cli)` | Sends `001`–`005` exactly once after `PASS`, `NICK`, and `USER` |

`maybeWelcome()` uses `Client::isWelcomed()` as a latch. It also emits the user portion of the greeting with `~` when the username is empty.

### 2.9 Reply helpers

| Function | Purpose |
|---|---|
| `target(cli)` | Returns the nick, or `*` before the nick is known |
| `numeric(cli, code, text)` | Builds `:<server> <code> <target> <text>\r\n` |
| `userModes(cli)` | Returns `+i` or `+` for numeric `221` |
| `matchesMask(mask, value)` | Wildcard match with `*`/`?` using RFC 1459 casemapping |
| `sharesChannel(one, other)` | True when both clients are members of at least one channel |
| `sendWhoEntry(cli, other, channel)` | Emits one numeric `352` line |
| `sendWhoisChannels(cli, other)` | Emits numeric `319` when the target is on any channel |
| `sendTopic(cli, channel)` | Emits `331`, or `332` plus `333` |

`WHO` masks match **nicknames only** in this implementation; `matchesMask()` is not applied to user or host fields.

### 2.10 Channel helpers

| Function | Purpose |
|---|---|
| `findChannel(name)` | Looks up a channel by RFC-lowercased name |
| `isValidChannelName(name)` | Validates length, `#`/`&` prefix, and forbidden characters |
| `broadcast(channel, line, except)` | Queues one line to every member except `except` |
| `sendNames(channel, cli)` | Emits wrapped `353` lines for one channel |
| `removeFromChannel(key, cli)` | Removes membership and promotes a remaining member if needed |
| `removeFromAllChannels(cli, reason, announce)` | Used by `QUIT`, server-side cleanup, and `JOIN 0` |

`broadcast()` skips clients already marked closing, so a dead peer cannot receive new queued data.

### 2.11 Namespace helpers in `Server.cpp`

These are file-local helpers rather than class members:

| Helper | Purpose |
|---|---|
| `isPreRegistrationCommand(cmd)` | Defines commands allowed before registration |
| `toUpper(str)` | Uppercases command names and CAP subcommands |
| `splitComma(value)` | Splits comma lists for `JOIN`, `PART`, `NAMES`, `PRIVMSG`, `NOTICE` |
| `formatCreatedAt()` | Builds the UTC timestamp for numeric `003` |
| `capLine(line)` | Enforces the 510-byte output line cap and CRLF terminator |
| `parsePositiveSize(value, result)` | Parses a strictly positive channel user limit |
| `hasInvisibleUserMode(value)` | Parses USER bit 8 or lenient `+i` |

---

## 3. Networking concepts

### 3.1 Listener setup

The server uses one IPv4 TCP listening socket:

```cpp
fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
::fcntl(fd_, F_SETFL, O_NONBLOCK);
::bind(fd_, (struct sockaddr*)&addr_, sizeof(addr_));
::listen(fd_, SOMAXCONN);
```

- `AF_INET` selects IPv4.
- `SOCK_STREAM` selects TCP.
- `SO_REUSEADDR` allows immediate rebinding after `TIME_WAIT`.
- `O_NONBLOCK` prevents setup and I/O calls from blocking the single thread.
- `htons(port_)` converts the port to network byte order.
- `INADDR_ANY` binds all local IPv4 interfaces.

### 3.2 Event multiplexing

The server uses a single `poll()` call:

```cpp
int ready = ::poll(&pfds_[0], static_cast<nfds_t>(pfds_.size()), -1);
```

A timeout of `-1` means the process sleeps until something is ready. There are no timers, threads, or busy loops.

Each `pollfd` contains:

- `fd`: listener or client descriptor
- `events`: initially `POLLIN`; `POLLOUT` is added only while output is queued
- `revents`: filled by `poll()`

Because `poll()` is level-triggered, doing only one `accept()`, `recv()`, or `send()` per event is safe: remaining work is reported again on the next iteration.

### 3.3 Accepted connections

`handleClientConn()` performs exactly one `accept()` per listener `POLLIN` event. It then:

1. Sets `O_NONBLOCK` on the accepted descriptor using one `fcntl()` call.
2. Converts the peer address with `inet_ntop()`.
3. Creates a `Client(fd, peer)`.
4. Registers the client in `clients_`.
5. Appends a `pollfd` with `POLLIN` to `pfds_`.

### 3.4 Reading

`handleClientRead()` performs exactly one `recv()`:

```cpp
ssize_t bytes = ::recv(fd, buff, sizeof(buff), 0);
```

- `bytes < 0`: schedule removal.
- `bytes == 0`: clean EOF; drain queued output first, otherwise remove now.
- `bytes > 0`: append to `inBuffer_`, then call `processMessages()`.

There is no `errno` check after `recv()`. A non-blocking descriptor and level-triggered `poll()` make retry loops unnecessary.

### 3.5 Writing

`handleClientWrite()` performs exactly one `send()`:

```cpp
ssize_t sent = ::send(fd, out.c_str(), out.size(), MSG_NOSIGNAL);
```

`MSG_NOSIGNAL` prevents a `SIGPIPE` from killing the process; `main()` also ignores `SIGPIPE`. A partial send only erases the bytes actually sent. When the buffer empties, `POLLOUT` is disabled.

### 3.6 Error and hangup events

- `POLLERR` / `POLLNVAL`: immediate removal.
- `POLLIN`: handled before hangup so buffered input is not lost.
- `POLLOUT`: handled only if the client was not scheduled for removal by the read step.
- `POLLHUP`: if output still exists, switch to graceful closing; otherwise remove.

### 3.7 Cleanup

`removeClient()` removes the client from all channels, releases its nickname, deletes the object, erases the `pollfd`, and calls `close(fd)`.

`~Server()` closes all clients and channels at shutdown.

---

## 4. The `start()` loop in detail

```text
require status_ == LISTENING
append listener pollfd with POLLIN

forever:
    ready = poll(pfds_, -1)
    if ready < 0: continue

    toRemove = empty set

    for each pollfd:
        skip if revents == 0 or fd already in toRemove

        if fd is listener:
            if POLLIN: handleClientConn()
            continue

        if POLLERR or POLLNVAL:
            add fd to toRemove
            continue

        if POLLIN: handleClientRead(fd, toRemove)
        if still alive and POLLOUT: handleClientWrite(fd, toRemove)
        if still alive and POLLHUP:
            if output pending: scheduleClose()
            else: add fd to toRemove

    add any closing client with an empty output buffer to toRemove

    for each fd in toRemove:
        removeClient(fd)
```

Exceptions from one event batch are caught and logged so a single bad client cannot terminate the process.

---

## 5. Parsing and dispatch

### 5.1 Line framing

`processMessages()` extracts everything up to the next `\n`, erases it from `inBuffer_`, and strips a trailing `\r`. Bare LF is accepted as a leniency; output is always CRLF.

Empty lines are ignored. Lines longer than 510 bytes receive numeric `417` and are not parsed.

If the remaining input exceeds `MAX_IN_BUFFER`, the server queues:

```irc
ERROR :Input buffer overflow
```

and schedules the client for closure.

### 5.2 Message parsing

`parseMessage()` from `Message.cpp` splits the line into prefix, uppercased command, and parameters. See [`Message.md`](Message.md) for the full grammar walkthrough.

### 5.3 Dispatch

`handleCommand()`:

1. Returns immediately if the client is closing.
2. Returns `451` if unregistered and the command is not pre-registration-safe.
3. Returns `421` if the command is not in `handlers_`.
4. Calls the member function through `this->*(it->second)`.

---

## 6. RFC 2812 adherence

| Area | Implementation |
|---|---|
| Message format | Optional prefix, command, middle/trailing parameters; see `Message.md` |
| Registration | `PASS`, `NICK`, `USER`; `001`–`005` on completion |
| Numerics | RFC-shaped target parameter and `:`-prefixed text where required |
| Casemapping | RFC 1459 via `toIrcLower()` for nicks and channels |
| Channels | `#`/`&` names, membership, topics, operators, invites, modes |
| Messaging | `PRIVMSG` and `NOTICE` to users or channels |
| Modes | User `i`; channel `i`, `t`, `k`, `l`, `o` |
| ISUPPORT | `005` advertises `CHANTYPES`, `PREFIX`, `CHANMODES`, `CASEMAPPING`, `NETWORK` |

### Deliberate deviations

| Behavior | Reason |
|---|---|
| Bare LF input accepted | `nc`-style testing convenience |
| PASS accepted in any pre-registration order | Lenient handshaking |
| `451` before `421` | irssi sends commands too early |
| Single-line CAP replies | Avoids multiline CAP state machine |
| `341 <nick> <channel>` | Matches irssi's `event_sent_invite` |
| Empty ban list via `368` | Avoids irssi's post-join `472` |
| Sole operator cannot self-deop | Prevents unmanaged channels |

---

## 7. Commands implemented

| Command | Handler | Main behavior | Key replies/errors |
|---|---|---|---|
| `PASS <password>` | `cmdPass` | Validates password, sets `PASS` flag | `461`, `464`, `462`; may trigger `001`–`005` |
| `NICK <nick>` | `cmdNick` | Validates and claims a unique nick, broadcasts rename | `431`, `432`, `433`; `NICK` notice |
| `USER <user> <mode> <unused> :<real>` | `cmdUser` | Stores identity, parses bit 8 into `+i`, sets `USER` flag | `461`, `462`; may trigger welcome |
| `QUIT [:<reason>]` | `cmdQuit` | Broadcasts departure, cleans channels, closes link | `ERROR :Closing Link...` |
| `PING <origin>` | `cmdPing` | Replies with server-origin PONG | `409`; `PONG` |
| `PONG [params]` | `cmdPong` | Accepted and ignored | none |
| `CAP <sub> [params]` | `cmdCap` | Minimal IRCv3 negotiation | `CAP * LS/LIST/NAK` |
| `MODE <target> [modes]` | `cmdMode` | User `+i`/`-i` or channel mode query/change | `221`, `324`, `368`, `501`, `502`, `403`, `442`, `482`, `472`, `461`, `696`, `401`, `441`; `MODE` broadcast |
| `MOTD` | `cmdMotd` | Static message of the day | `375`, `372`, `376` |
| `LUSERS` | `cmdLusers` | Counts visible/invisible/total clients | `251`, `255` |
| `VERSION` | `cmdVersion` | Reports version and server name | `351` |
| `WHO [mask]` | `cmdWho` | Lists matching users or channel members | `352`, `315` |
| `WHOIS [target] <nick>` | `cmdWhois` | Returns identity, server, and channels | `431`, `401`, `311`, `312`, `319`, `318` |
| `JOIN <chan[,chan]> [key[,key]]` | `cmdJoin` | Creates/joins channels, sends topic and names | `461`, `476`, `475`, `473`, `471`; `JOIN`, `331`/`332`/`333`, `353`, `366` |
| `JOIN 0` | `cmdJoin` | Parts every joined channel | `PART` broadcasts |
| `PART <chan[,chan]> [:<reason>]` | `cmdPart` | Leaves channels and broadcasts reason | `461`, `403`, `442`; `PART` broadcast |
| `PRIVMSG <targets> :<text>` | `cmdPrivmsg` | Relays to users or channels | `411`, `412`, `401`, `403`, `404`; `PRIVMSG` |
| `NOTICE <targets> :<text>` | `cmdNotice` | Same delivery, but errors are suppressed | `NOTICE` |
| `KICK <chan> <nick> [:<reason>]` | `cmdKick` | Operator-only removal from a channel | `461`, `403`, `442`, `482`, `401`, `441`; `KICK` broadcast |
| `INVITE <nick> <chan>` | `cmdInvite` | Adds invitation and notifies target | `461`, `401`, `403`, `442`, `443`, `482`; `341`, `INVITE` |
| `TOPIC <chan> [:<topic>]` | `cmdTopic` | Queries or sets a topic | `461`, `403`, `442`, `482`; `331`/`332`/`333` or `TOPIC` broadcast |
| `NAMES [chan[,chan]]` | `cmdNames` | Lists members per channel | `353`, `366` |
| `LIST` | `cmdList` | Lists all channels with counts and topics | `321`, `322`, `323` |

Notes:

- `LIST` ignores mask arguments.
- `WHO` masks match nicknames only.
- `WHOIS` ignores a target server parameter and uses the last parameter as the nick.
- `NOTICE` does not generate automatic errors for unknown targets.

---

## 8. Invariants and edge cases

- A nickname is unique under RFC 1459 casemapping.
- A channel name is unique under RFC 1459 casemapping.
- A channel with members always has at least one operator.
- `MODE -o` on the only member is ignored.
- `PART`, `QUIT`, and `KICK` promote another member when the last operator leaves.
- Empty channels are deleted.
- Invisible users are hidden from `WHO *` and `WHO #chan` according to membership rules.
- Output is always CRLF and never longer than 510 payload bytes per line.
- Closing clients are skipped by `broadcast()`.

---

## 9. Testing

See [`IMPLEMENTATION.md`](IMPLEMENTATION.md#16-testing) for the socket-level suite and the real irssi smoke test. The server-specific behaviors are covered by tests for registration, event ordering, modes, channels, invisibility, and output capping.
